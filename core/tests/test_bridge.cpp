// Bridge: newline-delimited JSON over loopback TCP (no MPI).
#include <winsock2.h>
#include <ws2tcpip.h>

#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

#include "shardvault/bridge.hpp"

using namespace shardvault;

static int failures = 0;
static void expect(bool cond, const char* what) {
  std::printf("[%s] %s\n", cond ? " ok " : "FAIL", what);
  if (!cond) ++failures;
}

static SOCKET connect_to(int port) {
  SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(static_cast<u_short>(port));
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (::connect(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) {
    ::closesocket(s);
    return INVALID_SOCKET;
  }
  return s;
}

static void send_text(SOCKET s, const std::string& t) { ::send(s, t.data(), static_cast<int>(t.size()), 0); }

// Reads one line (up to '\n'); empty string on timeout or close.
static std::string read_line(SOCKET s, int timeout_ms = 2000) {
  DWORD to = static_cast<DWORD>(timeout_ms);
  ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&to), sizeof(to));
  std::string line;
  char c;
  while (::recv(s, &c, 1, 0) == 1) {
    if (c == '\n') return line;
    line.push_back(c);
  }
  return "";
}

static bool wait_request(Bridge& b, Bridge::Request& r, int timeout_ms = 2000) {
  auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (std::chrono::steady_clock::now() < end) {
    if (b.poll(r)) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return false;
}

int main() {
  WSADATA wsa;
  WSAStartup(MAKEWORD(2, 2), &wsa);

  std::string err;
  Bridge b;
  expect(b.start(0, err) && b.port() > 0, "starts on a free port of 127.0.0.1");

  {  // a second server on the same port is refused with a message
    Bridge other;
    std::string e2;
    expect(!other.start(b.port(), e2) && !e2.empty(), "a port already in use is reported, not ignored");
  }

  SOCKET c1 = connect_to(b.port());
  expect(c1 != INVALID_SOCKET, "a client can connect");

  {  // two lines in one packet arrive in order
    send_text(c1, "{\"id\":1,\"op\":\"a\"}\n{\"id\":2,\"op\":\"b\"}\n");
    Bridge::Request r1, r2;
    bool got = wait_request(b, r1) && wait_request(b, r2);
    expect(got && r1.msg["id"] == 1 && r2.msg["id"] == 2 && r1.msg["op"] == "a" && r2.msg["op"] == "b",
           "two lines in one packet are delivered in order");
  }
  {  // one line split over two packets
    send_text(c1, "{\"id\":3,\"op\":\"sp");
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    send_text(c1, "lit\"}\n");
    Bridge::Request r;
    expect(wait_request(b, r) && r.msg["id"] == 3 && r.msg["op"] == "split", "a line split over two packets is joined");
  }
  {  // reply goes to the right connection and carries the id
    SOCKET c2 = connect_to(b.port());
    send_text(c2, "{\"id\":7,\"op\":\"who\"}\n");
    Bridge::Request r;
    wait_request(b, r);
    b.reply(r.conn, {{"id", 7}, {"ok", true}, {"who", "c2"}});
    auto line = read_line(c2);
    auto j = nlohmann::json::parse(line, nullptr, false);
    expect(!j.is_discarded() && j["id"] == 7 && j["ok"] == true && j["who"] == "c2", "a reply reaches the sender with its id");
    expect(read_line(c1, 200).empty(), "the other connection receives nothing");
    ::closesocket(c2);
  }
  {  // malformed JSON gets an error reply and does not reach the queue
    send_text(c1, "this is not json\n");
    auto j = nlohmann::json::parse(read_line(c1), nullptr, false);
    Bridge::Request r;
    expect(!j.is_discarded() && j["ok"] == false && j.contains("error"), "malformed JSON gets an error reply");
    expect(!wait_request(b, r, 100), "and it is not queued");
    send_text(c1, "[1,2,3]\n");
    j = nlohmann::json::parse(read_line(c1), nullptr, false);
    expect(!j.is_discarded() && j["ok"] == false, "JSON that is not an object is refused");
  }
  {  // a line that is too long is refused, and the connection still works afterwards
    std::string big(Bridge::kMaxLineBytes + 1000, 'x');
    send_text(c1, big + "\n");
    auto j = nlohmann::json::parse(read_line(c1), nullptr, false);
    expect(!j.is_discarded() && j["ok"] == false, "a line over 64 KB is refused");
    send_text(c1, "{\"id\":9,\"op\":\"after\"}\n");
    Bridge::Request r;
    expect(wait_request(b, r) && r.msg["id"] == 9, "the connection works after an oversized line");
  }
  {  // a client that disconnects is cleaned up; replying to it fails without crashing
    SOCKET c3 = connect_to(b.port());
    send_text(c3, "{\"id\":11,\"op\":\"bye\"}\n");
    Bridge::Request r;
    wait_request(b, r);
    ::closesocket(c3);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    bool ok = true;
    for (int i = 0; i < 5 && ok; ++i) {  // the first send after a close may still succeed locally
      ok = b.reply(r.conn, {{"id", 11}, {"ok", true}});
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    expect(!ok, "reply to a disconnected client returns false");
    expect(!b.reply(9999, {{"id", 1}}), "reply to an unknown connection returns false");
  }

  ::closesocket(c1);
  auto t0 = std::chrono::steady_clock::now();
  b.stop();
  double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  expect(s < 2.0, "stop() joins every thread promptly");
  b.stop();
  expect(true, "stop() twice is harmless");

  WSACleanup();
  std::printf(failures ? "\n%d CHECK(S) FAILED\n" : "\nALL BRIDGE TESTS PASSED\n", failures);
  return failures ? 1 : 0;
}
