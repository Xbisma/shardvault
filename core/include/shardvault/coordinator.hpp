// Coordinator (MPI rank 0): metadata, placement, quorum writes/reads, failure detection,
// automatic repair and the command shell.
#pragma once

#include <mpi.h>

#include <chrono>
#include <cstdint>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "shardvault/health_tracker.hpp"
#include "shardvault/repair_planner.hpp"

namespace shardvault {

// One unique chunk (identified by its SHA-256) and the nodes that hold a copy on disk.
// `replicas` also lists nodes that are currently dead: their copy is still on disk and
// counts again when the node comes back.
struct ChunkInfo {
  uint32_t size = 0;
  std::vector<int> replicas;  // sorted ranks
};

struct FileMeta {
  uint64_t size = 0;
  int version = 1;                  // incremented when a name is overwritten
  std::vector<std::string> chunks;  // chunk ids (hashes) in file order
};

struct GetStats {
  int bad_replicas = 0;  // copies that were missing or failed the SHA-256 check
  int fallbacks = 0;     // chunks that needed a replica beyond the first R
  int timeouts = 0;      // replies that never arrived
  int degraded = 0;      // chunks read from a single live copy
  double seconds = 0;
};

class Coordinator {
 public:
  Coordinator(int world_size, std::string data_dir);

  // Runs one command (batch mode), a script file, or, if both are empty, an interactive
  // shell on stdin. Returns the process exit code. Always shuts the storage nodes down.
  int run(const std::vector<std::string>& command, const std::string& script_path);

 private:
  using Clock = std::chrono::steady_clock;

  struct Repair {
    std::string hash;
    int source = 0;
    int target = 0;
    double started = 0;
  };

  // ---- commands
  bool execute(const std::vector<std::string>& args, int& rc);  // false = quit
  bool put_file(const std::string& path, const std::string& name);
  bool get_file(const std::string& name, const std::string& out_path, GetStats& stats);
  void list_files() const;
  void print_status() const;
  void print_nodes();
  void print_health();
  int selftest(int megabytes);
  int faulttest(int megabytes);

  // ---- failure simulation
  void crash_node(int rank);
  void restore_node(int rank);

  // ---- event pump: heartbeats, failure detection, repairs, metrics
  double now() const;
  void poll_events();
  bool wait_message(int tag, double timeout_s, std::vector<uint8_t>& msg, MPI_Status& st);
  bool wait_until(const std::function<bool()>& cond, double timeout_s);
  void on_node_dead(int rank, double t);
  void on_node_alive(int rank, double t);
  void handle_replica_ack(const std::vector<uint8_t>& msg);
  void repair_tick(double t);
  void fail_repair(const Repair& r, const char* why);
  void update_metrics(double t);
  void finish_repairs(double timeout_s);
  void drain_stray_messages();

  // ---- helpers
  std::vector<NodeView> node_views() const;
  int live_count(const ChunkInfo& c) const;
  int unrepaired_chunks() const;  // chunks with 1..desired-1 live copies
  bool fully_repaired() const { return repairs_.empty() && unrepaired_chunks() == 0; }
  std::vector<int> place_chunk(std::vector<uint64_t>& pending);
  bool fetch_chunk(int rank, const std::string& hash, uint32_t size, std::vector<uint8_t>& out);
  void add_replica(const std::string& hash, int rank);
  void load_metadata();
  void save_metadata();
  void shutdown_nodes();
  void log_event(const std::string& event, int node, const std::string& detail);
  void note(const std::string& message);

  int world_size_;
  std::string data_dir_;
  Clock::time_point t0_;
  HealthTracker tracker_;

  std::map<std::string, FileMeta> files_;
  std::map<std::string, ChunkInfo> chunks_;
  std::map<int, uint64_t> node_chunks_;  // rank -> number of chunk copies stored
  bool meta_dirty_ = false;
  uint32_t next_seq_ = 1;                // global request ids (stale replies are recognisable)

  // repair engine
  std::map<uint32_t, Repair> repairs_;   // in flight, by request id
  std::map<std::string, int> repair_attempts_;
  double last_repair_tick_ = 0;
  double recovery_start_ = -1;           // time of the failure that started the current recovery
  double last_recovery_seconds_ = -1;
  int repairs_done_ = 0, repairs_failed_ = 0;

  // metrics (chunk-seconds spent below 3 and below 2 live copies)
  double last_metric_t_ = 0;
  int cnt_under_full_ = 0, cnt_at_risk_ = 0;
  double under_full_seconds_ = 0, at_risk_seconds_ = 0;

  std::vector<char> simulated_crash_;    // for display only
  std::ofstream events_;

  // test hook: called before each upload batch is sent (used by faulttest)
  std::function<void(std::size_t)> before_batch_hook_;
};

}  // namespace shardvault
