#include "shardvault/bridge.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>

namespace shardvault {

struct Bridge::Conn {
  int id = 0;
  SOCKET sock = INVALID_SOCKET;
  std::mutex send_m;
  std::atomic<bool> open{true};
  ~Conn() {
    if (sock != INVALID_SOCKET) ::closesocket(sock);
  }
};

namespace {
SOCKET to_sock(std::uintptr_t v) { return static_cast<SOCKET>(v); }
}  // namespace

bool Bridge::start(int port, std::string& error) {
  if (running_) return true;
  WSADATA wsa;
  if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
    error = "WSAStartup failed";
    return false;
  }
  wsa_started_ = true;

  SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == INVALID_SOCKET) {
    error = "cannot create socket";
    WSACleanup();
    wsa_started_ = false;
    return false;
  }
  // No SO_REUSEADDR on Windows: it would let two servers share one port.
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(static_cast<u_short>(port));
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // 127.0.0.1 only (D-029)
  if (::bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || ::listen(s, 8) != 0) {
    error = "cannot listen on 127.0.0.1:" + std::to_string(port) + " (is the port already in use?)";
    ::closesocket(s);
    WSACleanup();
    wsa_started_ = false;
    return false;
  }
  int len = sizeof(addr);
  ::getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len);
  port_ = ntohs(addr.sin_port);

  listen_sock_ = static_cast<std::uintptr_t>(s);
  running_ = true;
  accept_thread_ = std::thread(&Bridge::accept_loop, this);
  return true;
}

void Bridge::stop() {
  if (!running_.exchange(false)) return;
  if (listen_sock_ != static_cast<std::uintptr_t>(-1)) {
    ::closesocket(to_sock(listen_sock_));  // unblocks accept()
    listen_sock_ = static_cast<std::uintptr_t>(-1);
  }
  if (accept_thread_.joinable()) accept_thread_.join();

  std::vector<std::thread> readers;
  {
    std::lock_guard<std::mutex> lock(conns_m_);
    for (auto& c : conns_) {
      c->open = false;
      ::shutdown(c->sock, SD_BOTH);  // unblocks recv()
    }
    readers.swap(readers_);
  }
  for (auto& t : readers)
    if (t.joinable()) t.join();
  {
    std::lock_guard<std::mutex> lock(conns_m_);
    conns_.clear();  // each Conn closes its socket when the last reference goes
  }
  if (wsa_started_) {
    WSACleanup();
    wsa_started_ = false;
  }
}

void Bridge::accept_loop() {
  while (running_) {
    SOCKET cs = ::accept(to_sock(listen_sock_), nullptr, nullptr);
    if (cs == INVALID_SOCKET) {
      if (!running_) break;
      continue;
    }
    BOOL nodelay = TRUE;
    ::setsockopt(cs, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));
    auto c = std::make_shared<Conn>();
    c->sock = cs;
    std::lock_guard<std::mutex> lock(conns_m_);
    if (!running_) {
      ::closesocket(cs);
      break;
    }
    c->id = next_conn_++;
    // Forget connections that already closed (their reader thread has finished its work).
    conns_.erase(std::remove_if(conns_.begin(), conns_.end(),
                                [](const std::shared_ptr<Conn>& x) { return !x->open; }),
                 conns_.end());
    conns_.push_back(c);
    readers_.emplace_back(&Bridge::read_loop, this, c);
  }
}

void Bridge::read_loop(std::shared_ptr<Conn> c) {
  std::string buf;
  bool skipping = false;  // inside a line that was too long: drop bytes until its newline
  char chunk[4096];
  while (c->open) {
    int n = ::recv(c->sock, chunk, sizeof(chunk), 0);
    if (n <= 0) break;
    for (int i = 0; i < n; ++i) {
      const char ch = chunk[i];
      if (ch == '\n') {
        if (skipping) {
          skipping = false;
        } else if (!buf.empty()) {
          handle_line(c, buf);
        }
        buf.clear();
      } else if (!skipping) {
        buf.push_back(ch);
        if (buf.size() > kMaxLineBytes) {
          send_line(c, {{"id", nullptr}, {"ok", false}, {"error", "request line too long"}});
          buf.clear();
          skipping = true;
        }
      }
    }
  }
  c->open = false;
}

void Bridge::handle_line(const std::shared_ptr<Conn>& c, const std::string& line) {
  nlohmann::json j = nlohmann::json::parse(line, nullptr, false);
  if (j.is_discarded() || !j.is_object()) {
    send_line(c, {{"id", nullptr}, {"ok", false}, {"error", "malformed JSON request"}});
    return;
  }
  std::lock_guard<std::mutex> lock(q_m_);
  queue_.push_back(Request{c->id, std::move(j)});
}

bool Bridge::poll(Request& out) {
  std::lock_guard<std::mutex> lock(q_m_);
  if (queue_.empty()) return false;
  out = std::move(queue_.front());
  queue_.pop_front();
  return true;
}

std::shared_ptr<Bridge::Conn> Bridge::find(int id) {
  std::lock_guard<std::mutex> lock(conns_m_);
  for (auto& c : conns_)
    if (c->id == id) return c;
  return nullptr;
}

bool Bridge::send_line(const std::shared_ptr<Conn>& c, const nlohmann::json& j) {
  if (!c || !c->open) return false;
  // error_handler_t::replace: a stray non-UTF-8 byte (for example in a file name) must not throw.
  std::string s = j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
  s.push_back('\n');
  std::lock_guard<std::mutex> lock(c->send_m);
  std::size_t off = 0;
  while (off < s.size()) {
    int n = ::send(c->sock, s.data() + off, static_cast<int>(s.size() - off), 0);
    if (n <= 0) {
      c->open = false;
      return false;
    }
    off += static_cast<std::size_t>(n);
  }
  return true;
}

bool Bridge::reply(int conn, const nlohmann::json& response) { return send_line(find(conn), response); }

}  // namespace shardvault
