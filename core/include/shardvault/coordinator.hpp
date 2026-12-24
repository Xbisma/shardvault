// Coordinator (MPI rank 0): metadata, placement, quorum writes/reads, failure detection,
// automatic repair and the command shell.
#pragma once

#include <mpi.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "shardvault/bridge.hpp"
#include "shardvault/config.hpp"
#include "shardvault/health_tracker.hpp"
#include "shardvault/repair_planner.hpp"
#include "shardvault/schedule.hpp"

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

struct PutStats {        // Phase 5: filled by put_file for the benchmarks
  double seconds = 0;
  double hash_seconds = 0;
  int timeouts = 0;
  std::size_t chunks = 0;
};

class Coordinator {
 public:
  Coordinator(int world_size, std::string data_dir);

  // Runs one command (batch mode), a script file, or, if both are empty, an interactive
  // shell on stdin. Returns the process exit code. Always shuts the storage nodes down.
  int run(const std::vector<std::string>& command, const std::string& script_path);

  // Phase 4: with a port > 0, run() also serves the dashboard bridge (127.0.0.1:port) and keeps
  // running when stdin ends. It stops on `quit` or on the bridge op `shutdown`.
  void enable_bridge(int port) { bridge_port_ = port; }

  // Phase 5: copies per chunk (1..3, default kReplicationFactor). For experiments on a fresh data folder.
  void set_replicas(int n) { replicas_ = n < 1 ? 1 : (n > kReplicationFactor ? kReplicationFactor : n); }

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
  bool put_file(const std::string& path, const std::string& name, PutStats* stats = nullptr);
  bool get_file(const std::string& name, const std::string& out_path, GetStats& stats);
  void list_files() const;
  void print_status() const;
  void print_nodes();
  void print_health();
  bool delete_file(const std::string& name, int& chunks_freed);  // Phase 4: rm
  int selftest(int megabytes);
  int faulttest(int megabytes);
  int cuttest(bool precopy_on, int megabytes, double cut_s = 10, double lead_s = 6);
  int bench(int megabytes, int runs);              // Phase 5: E3/E4 throughput
  int recoverytest(int megabytes, int rank);       // Phase 5: E5 crash recovery time
  uint64_t disk_bytes() const;                     // bytes of chunk files under data_dir_/node_*

  // ---- power schedule (Phase 3)
  bool cmd_cut(const std::vector<std::string>& args);
  bool cmd_power(const std::vector<std::string>& args);
  int add_cut(int zone, double start_wall, double duration);
  void print_cuts() const;
  void save_schedule();

  // ---- bridge (Phase 4). Threads of the Bridge only do sockets; every request is run here,
  // on the main thread, which is the only one that calls MPI.
  void serve_bridge();                                          // called by poll_events
  nlohmann::json handle_request(const nlohmann::json& req);     // quick and heavy ops
  static bool is_heavy_op(const std::string& op);
  nlohmann::json nodes_json();
  nlohmann::json zones_json() const;
  nlohmann::json cuts_json() const;
  nlohmann::json health_json() const;
  nlohmann::json files_json() const;
  nlohmann::json chunk_map_json() const;  // which nodes hold each chunk
  nlohmann::json events_json(uint64_t since) const;
  nlohmann::json snapshot_json();
  // Prints a message like printf and remembers it (without "error: " and the newline) in
  // last_error_, so the bridge can return the reason of a failed put/get/delete.
  void errorf(const char* fmt, ...) __attribute__((format(gnu_printf, 2, 3)));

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
  void cancel_repairs_of(int rank);
  void poll_power(double t);                    // power simulator + policy flags
  void power_off_node(int rank, double t);
  void power_on_node(int rank, double t);
  void trim_tick(double t);                     // drop surplus copies after a quiet period
  void handle_replica_ack(const std::vector<uint8_t>& msg);
  void repair_tick(double t);
  void fail_repair(const Repair& r, const char* why);
  void update_metrics(double t);
  void finish_repairs(double timeout_s);
  void drain_stray_messages();

  // ---- helpers
  // One definition of "usable", used everywhere (see repair_planner.hpp):
  bool up(int r) const { return tracker_.alive(r); }                     // can answer now
  bool staying(int r) const { return tracker_.alive(r) && !leaving_[static_cast<std::size_t>(r)]; }
  // Physical truth kept by the power simulator (independent of what the coordinator believes).
  // A folder written by more nodes than are running now also lists ranks that do not exist: no power.
  bool powered(int r) const {
    return r < world_size_ && !simulated_crash_[static_cast<std::size_t>(r)] &&
           !power_off_[static_cast<std::size_t>(r)];
  }
  bool any_leaving() const;
  const char* state_name(int rank) const;  // ALIVE / LEAVING / OFF / DEAD
  double wall_now() const;                 // seconds since 1970 (the schedule uses wall-clock time)
  std::vector<NodeView> node_views() const;
  int live_count(const ChunkInfo& c) const;     // staying copies (the ones that count)
  int up_count(const ChunkInfo& c) const;       // copies that can answer now
  int powered_count(const ChunkInfo& c) const;  // copies on physically powered nodes
  int count_unprotected() const;                // chunks with fewer staying copies than desired
  int unrepaired_chunks() const;  // chunks with a source but fewer staying copies than desired
  bool fully_repaired() const { return repairs_.empty() && unrepaired_chunks() == 0; }
  std::vector<int> place_chunk(std::vector<uint64_t>& pending);
  // W: 2 copies, or 1 if the cluster is set up with a single copy or a single storage node.
  // Nodes that are down do NOT lower it.
  std::size_t write_quorum() const {
    return static_cast<std::size_t>(std::min({kWriteQuorum, replicas_, world_size_ - 1}));
  }
  // `bad` is set when the node answered but its copy is missing or damaged (not when it was silent).
  bool fetch_chunk(int rank, const std::string& hash, uint32_t size, std::vector<uint8_t>& out, bool& bad);
  void add_replica(const std::string& hash, int rank);
  void drop_bad_copy(const std::string& hash, int rank);  // forget a damaged copy; repair makes a new one
  int release_chunks(const std::vector<std::string>& hashes);  // frees those that no file uses any more
  void send_delete(const std::string& hash, int rank);
  void read_inventory(int rank, const std::vector<uint8_t>& msg);
  void delete_unknown_copies();                 // chunk files on a node's disk that the metadata does not know
  // Phase 5b: chunk copies written by an upload that then failed. Sends a DELETE for every (chunk, node)
  // pair the metadata does not know, so a failed upload leaves no stray files on responsive nodes.
  void discard_strays(const std::vector<std::pair<std::string, int>>& strays);
  void load_metadata();
  bool read_metadata(const std::string& path);  // false: missing or damaged (nothing is loaded)
  bool save_metadata();                         // false: not written, tried again at the next poll
  bool nodes_ready();                           // start: inventories received, metadata usable
  void shutdown_nodes();
  void log_event(const std::string& event, int node, const std::string& detail);
  void note(const std::string& message);

  int world_size_;
  std::string data_dir_;
  int replicas_ = kReplicationFactor;    // N; W and R are min(2, N)
  Clock::time_point t0_;
  HealthTracker tracker_;

  std::map<std::string, FileMeta> files_;
  std::map<std::string, ChunkInfo> chunks_;
  std::map<int, uint64_t> node_chunks_;  // rank -> number of chunk copies stored
  bool meta_dirty_ = false;
  bool meta_found_ = false;              // metadata was read from disk at start
  bool meta_save_failed_ = false;        // the last save failed (reported once)
  std::string meta_error_;               // metadata exists but cannot be read: do not start
  std::map<int, std::vector<std::string>> inventories_;  // rank -> chunks on its disk, not yet checked
  std::size_t reads_done_ = 0;           // downloads so far: each one starts at other copies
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
  int cnt_under_full_ = 0, cnt_at_risk_ = 0;  // metrics use the physical state (powered copies)
  double under_full_seconds_ = 0, at_risk_seconds_ = 0;

  std::vector<char> simulated_crash_;    // the `crash` command (physical truth)

  // power simulator ("the world") and policy ("the coordinator's brain"), Phase 3
  Schedule schedule_;
  bool precopy_ = true;                  // policy: read the schedule and copy before a cut
  double lead_ = kPowerCutLeadTimeSec;   // seconds before a cut when copying starts
  std::vector<char> power_off_;          // world: the node's zone has no power
  std::vector<char> planned_off_;        // policy: the coordinator knew about the cut (state OFF)
  std::vector<char> leaving_;            // policy: the node's zone loses power within the lead time
  double last_poll_t_ = -1;             // time of the previous poll_events call
  double cur_poll_gap_ = 0;              // gap before the current poll_events call (stall detector)
  double max_poll_gap_ = 0;              // longest gap since it was last reset (reported by bench/cuttest)
  int stalls_ = 0;                       // gaps above kStallGapSec seen so far
  double last_activity_ = 0;             // last node state change or repair (trimming waits for quiet)
  double last_trim_check_ = 0;
  int busy_ops_ = 0;                     // running put/get: no trimming meanwhile
  bool protected_logged_ = true;         // `protected` already reported for this lead window
  double lead_started_ = -1;
  double last_protected_seconds_ = -1;
  int last_cut_unprotected_ = 0;         // the same count, also taken when pre-copy is off (dashboard)
  int unprotected_at_cut_ = -1;          // chunks still without their staying copies at the last cut
  double last_power_off_t_ = -1, last_power_on_t_ = -1;
  uint64_t precopy_copies_ = 0, precopy_bytes_ = 0;  // repairs finished during a lead window
  int trimmed_total_ = 0;
  double unavail_seconds_ = 0;           // chunk-seconds with no powered copy
  int cnt_unavail_ = 0;
  std::ofstream events_;

  // bridge (Phase 4)
  struct EventRec {
    uint64_t id;
    double t;
    std::string event;
    int node;
    std::string detail;
  };
  int bridge_port_ = 0;                      // 0 = no bridge
  std::unique_ptr<Bridge> bridge_;
  std::deque<Bridge::Request> heavy_q_;      // put / get / delete / shutdown wait here, one at a time
  bool serving_ = false;                     // re-entrancy guard of serve_bridge
  bool quit_requested_ = false;              // set by the bridge op `shutdown`
  std::string last_error_;
  std::deque<EventRec> event_ring_;          // the last 500 events, for the dashboard feed
  uint64_t next_event_id_ = 1;

  // test hook: called before each upload batch is sent (used by faulttest)
  std::function<void(std::size_t)> before_batch_hook_;
};

}  // namespace shardvault
