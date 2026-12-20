// TCP bridge between the dashboard (FastAPI) and the coordinator (Phase 4).
// Newline-delimited JSON on 127.0.0.1. Threads here only do sockets and a queue: they never
// call MPI. The coordinator's main thread pops requests with poll() and answers with reply().
#pragma once

#include <atomic>
#include <cstddef>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "json.hpp"  // nlohmann/json, vendored in core/third_party

namespace shardvault {

class Bridge {
 public:
  struct Request {
    int conn = 0;           // connection id, pass it back to reply()
    nlohmann::json msg;     // the parsed request (an object)
  };

  static constexpr std::size_t kMaxLineBytes = 64 * 1024;

  Bridge() = default;
  ~Bridge() { stop(); }
  Bridge(const Bridge&) = delete;
  Bridge& operator=(const Bridge&) = delete;

  // Binds 127.0.0.1:port (0 = any free port) and starts accepting. False if it cannot bind.
  bool start(int port, std::string& error);
  void stop();                       // closes every socket and joins every thread
  int port() const { return port_; }

  // Next parsed request, if any (non-blocking).
  bool poll(Request& out);
  // Sends one JSON line to a connection. False if the connection is gone.
  bool reply(int conn, const nlohmann::json& response);

 private:
  struct Conn;
  void accept_loop();
  void read_loop(std::shared_ptr<Conn> c);
  void handle_line(const std::shared_ptr<Conn>& c, const std::string& line);
  bool send_line(const std::shared_ptr<Conn>& c, const nlohmann::json& j);
  std::shared_ptr<Conn> find(int id);

  std::uintptr_t listen_sock_ = static_cast<std::uintptr_t>(-1);
  int port_ = 0;
  std::atomic<bool> running_{false};
  bool wsa_started_ = false;

  std::thread accept_thread_;
  std::mutex conns_m_;
  std::vector<std::shared_ptr<Conn>> conns_;
  std::vector<std::thread> readers_;
  int next_conn_ = 1;

  std::mutex q_m_;
  std::deque<Request> queue_;
};

}  // namespace shardvault
