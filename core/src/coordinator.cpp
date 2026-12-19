#include "shardvault/coordinator.hpp"

#include <mpi.h>
#include <omp.h>

#include <algorithm>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <sstream>
#include <thread>

#include "json.hpp"  // nlohmann/json, vendored in core/third_party
#include "shardvault/config.hpp"
#include "shardvault/protocol.hpp"
#include "shardvault/sha256.hpp"

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace shardvault {

namespace {

std::vector<std::string> tokenize(const std::string& line) {
  std::vector<std::string> out;
  std::string cur;
  bool in_quote = false, have = false;
  for (char c : line) {
    if (c == '"') {
      in_quote = !in_quote;
      have = true;
    } else if ((c == ' ' || c == '\t' || c == '\r') && !in_quote) {
      if (have) out.push_back(cur);
      cur.clear();
      have = false;
    } else {
      cur += c;
      have = true;
    }
  }
  if (have) out.push_back(cur);
  return out;
}

std::string join(const std::vector<std::string>& v) {
  std::string s;
  for (std::size_t i = 0; i < v.size(); ++i) s += (i ? " " : "") + v[i];
  return s;
}

double mb(double bytes) { return bytes / (1024.0 * 1024.0); }

std::string fmt(double v, int digits = 2) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%.*f", digits, v);
  return buf;
}

// Streams both files in 1 MB blocks and compares them.
bool files_equal(const std::string& a, const std::string& b) {
  std::ifstream fa(a, std::ios::binary), fb(b, std::ios::binary);
  if (!fa || !fb) return false;
  std::vector<char> ba(1 << 20), bb(1 << 20);
  for (;;) {
    fa.read(ba.data(), static_cast<std::streamsize>(ba.size()));
    fb.read(bb.data(), static_cast<std::streamsize>(bb.size()));
    if (fa.gcount() != fb.gcount()) return false;
    if (fa.gcount() == 0) return true;
    if (!std::equal(ba.begin(), ba.begin() + fa.gcount(), bb.begin())) return false;
  }
}

// Deterministic pseudo-random file.
void write_random_file(const std::string& path, std::size_t size, uint64_t seed) {
  std::mt19937_64 rng(seed);
  std::vector<uint64_t> block((1 << 20) / 8);
  std::ofstream o(path, std::ios::binary | std::ios::trunc);
  std::size_t left = size;
  while (left > 0) {
    for (auto& v : block) v = rng();
    std::size_t n = std::min<std::size_t>(left, block.size() * 8);
    o.write(reinterpret_cast<const char*>(block.data()), static_cast<std::streamsize>(n));
    left -= n;
  }
}

// stdin is read by a helper thread so the main thread keeps handling heartbeats.
// The helper never calls MPI (we run with MPI_THREAD_FUNNELED).
struct InputQueue {
  std::mutex m;
  std::deque<std::vector<std::string>> q;
  bool eof = false;
};

void reader_thread(std::shared_ptr<InputQueue> iq) {
  std::string line;
  while (std::getline(std::cin, line)) {
    auto args = tokenize(line);
    std::lock_guard<std::mutex> lock(iq->m);
    iq->q.push_back(std::move(args));
  }
  std::lock_guard<std::mutex> lock(iq->m);
  iq->eof = true;
}

}  // namespace

// ================================================================ construction, logging

Coordinator::Coordinator(int world_size, std::string data_dir)
    : world_size_(world_size),
      data_dir_(std::move(data_dir)),
      t0_(Clock::now()),
      tracker_(world_size, kHeartbeatTimeoutMs / 1000.0) {
  fs::create_directories(data_dir_);
  for (int r = 1; r < world_size_; ++r) node_chunks_[r] = 0;
  simulated_crash_.assign(static_cast<std::size_t>(world_size_), 0);
  load_metadata();
  tracker_.start(0.0);

  fs::path ev = fs::path(data_dir_) / "events.csv";
  bool fresh = !fs::exists(ev) || fs::file_size(ev) == 0;
  events_.open(ev, std::ios::app);
  if (fresh) events_ << "time_s,event,node,detail\n";
  log_event("coordinator_start", -1, "nodes=" + std::to_string(world_size_ - 1));
}

double Coordinator::now() const {
  return std::chrono::duration<double>(Clock::now() - t0_).count();
}

void Coordinator::log_event(const std::string& event, int node, const std::string& detail) {
  events_ << std::fixed << std::setprecision(3) << now() << "," << event << "," << node << ","
          << detail << "\n";
  events_.flush();
}

void Coordinator::note(const std::string& message) {
  std::printf("[%7.2fs] %s\n", now(), message.c_str());
  std::fflush(stdout);
}

// ================================================================ metadata

void Coordinator::load_metadata() {
  std::ifstream in(fs::path(data_dir_) / "metadata.json");
  if (!in) return;
  try {
    json j = json::parse(in);
    if (j.contains("chunks")) {
      for (auto& el : j.at("chunks").items()) {
        ChunkInfo ci;
        ci.size = el.value().at("size");
        ci.replicas = el.value().at("replicas").get<std::vector<int>>();
        chunks_[el.key()] = std::move(ci);
      }
      for (auto& el : j.at("files").items()) {
        FileMeta fm;
        fm.size = el.value().at("size");
        fm.version = el.value().at("version");
        fm.chunks = el.value().at("chunks").get<std::vector<std::string>>();
        files_[el.key()] = std::move(fm);
      }
    } else {
      // Phase 1 format: replicas were stored per chunk entry inside each file.
      for (auto& el : j.at("files").items()) {
        FileMeta fm;
        fm.size = el.value().at("size");
        fm.version = el.value().at("version");
        for (auto& c : el.value().at("chunks")) {
          std::string h = c.at("hash");
          ChunkInfo& ci = chunks_[h];
          ci.size = c.at("size");
          for (int r : c.at("replicas").get<std::vector<int>>()) {
            if (std::find(ci.replicas.begin(), ci.replicas.end(), r) == ci.replicas.end())
              ci.replicas.push_back(r);
          }
          fm.chunks.push_back(h);
        }
        files_[el.key()] = std::move(fm);
      }
    }
    for (auto& kv : chunks_) {
      std::sort(kv.second.replicas.begin(), kv.second.replicas.end());
      for (int r : kv.second.replicas) node_chunks_[r]++;
    }
  } catch (const std::exception& e) {
    std::fprintf(stderr, "warning: could not read metadata.json (%s); starting empty\n", e.what());
    files_.clear();
    chunks_.clear();
    for (auto& kv : node_chunks_) kv.second = 0;
  }
}

void Coordinator::save_metadata() {
  json files = json::object();
  for (const auto& [name, fm] : files_) {
    files[name] = {{"size", fm.size}, {"version", fm.version}, {"chunks", fm.chunks}};
  }
  json chunks = json::object();
  for (const auto& [hash, ci] : chunks_) {
    chunks[hash] = {{"size", ci.size}, {"replicas", ci.replicas}};
  }
  json j = {{"format", 2}, {"files", files}, {"chunks", chunks}};
  auto tmp = fs::path(data_dir_) / "metadata.json.tmp";
  {
    std::ofstream out(tmp, std::ios::trunc);
    out << j.dump(1);
  }
  std::error_code ec;
  fs::rename(tmp, fs::path(data_dir_) / "metadata.json", ec);
  meta_dirty_ = false;
}

void Coordinator::add_replica(const std::string& hash, int rank) {
  ChunkInfo& ci = chunks_[hash];
  if (std::find(ci.replicas.begin(), ci.replicas.end(), rank) != ci.replicas.end()) return;
  ci.replicas.push_back(rank);
  std::sort(ci.replicas.begin(), ci.replicas.end());
  node_chunks_[rank]++;
  meta_dirty_ = true;
}

// ================================================================ cluster view

std::vector<NodeView> Coordinator::node_views() const {
  std::vector<NodeView> v;
  for (int r = 1; r < world_size_; ++r) {
    auto it = node_chunks_.find(r);
    v.push_back({r, zone_of(r), tracker_.alive(r), it == node_chunks_.end() ? 0 : it->second});
  }
  return v;
}

int Coordinator::live_count(const ChunkInfo& c) const {
  int n = 0;
  for (int r : c.replicas) n += tracker_.alive(r) ? 1 : 0;
  return n;
}

int Coordinator::unrepaired_chunks() const {
  int alive = 0;
  for (int r = 1; r < world_size_; ++r) alive += tracker_.alive(r) ? 1 : 0;
  const int desired = std::min(kReplicationFactor, alive);
  int n = 0;
  for (const auto& kv : chunks_) {
    int live = live_count(kv.second);
    if (live >= 1 && live < desired) ++n;
  }
  return n;
}

// One replica per power zone (least-loaded live node of each zone). If some zones are
// down, extra live nodes are added so the chunk still gets as many copies as possible.
std::vector<int> Coordinator::place_chunk(std::vector<uint64_t>& pending) {
  auto load = [&](int r) { return node_chunks_[r] + pending[static_cast<std::size_t>(r)]; };
  std::vector<int> targets;
  for (int z = 0; z < kNumZones; ++z) {
    int best = -1;
    for (int r = 1; r < world_size_; ++r) {
      if (zone_of(r) != z || !tracker_.alive(r)) continue;
      if (best < 0 || load(r) < load(best)) best = r;
    }
    if (best >= 0) {
      targets.push_back(best);
      pending[static_cast<std::size_t>(best)]++;
    }
  }
  int alive = 0;
  for (int r = 1; r < world_size_; ++r) alive += tracker_.alive(r) ? 1 : 0;
  const std::size_t want = static_cast<std::size_t>(std::min(kReplicationFactor, alive));
  while (targets.size() < want) {
    int best = -1;
    for (int r = 1; r < world_size_; ++r) {
      if (!tracker_.alive(r) || std::find(targets.begin(), targets.end(), r) != targets.end())
        continue;
      if (best < 0 || load(r) < load(best)) best = r;
    }
    if (best < 0) break;
    targets.push_back(best);
    pending[static_cast<std::size_t>(best)]++;
  }
  return targets;
}

// ================================================================ event pump

void Coordinator::poll_events() {
  const double t = now();

  for (;;) {  // heartbeats
    int flag = 0;
    MPI_Status st;
    MPI_Iprobe(MPI_ANY_SOURCE, kTagHeartbeat, MPI_COMM_WORLD, &flag, &st);
    if (!flag) break;
    recv_message(st.MPI_SOURCE, kTagHeartbeat, &st);
    if (tracker_.heartbeat(st.MPI_SOURCE, t)) on_node_alive(st.MPI_SOURCE, t);
  }

  for (int r : tracker_.check(t)) on_node_dead(r, t);

  for (;;) {  // repair confirmations
    int flag = 0;
    MPI_Status st;
    MPI_Iprobe(MPI_ANY_SOURCE, kTagReplicaAck, MPI_COMM_WORLD, &flag, &st);
    if (!flag) break;
    auto msg = recv_message(st.MPI_SOURCE, kTagReplicaAck, &st);
    if (msg.size() >= kHeaderSize) handle_replica_ack(msg);
  }

  if (t - last_repair_tick_ >= 0.05) {
    last_repair_tick_ = t;
    repair_tick(t);
  }
  update_metrics(t);
}

// Waits for a message with `tag` (from anyone). `timeout_s` is the maximum time of silence.
// Keeps the event pump running while it waits.
bool Coordinator::wait_message(int tag, double timeout_s, std::vector<uint8_t>& msg,
                               MPI_Status& st) {
  const double start = now();
  for (;;) {
    int flag = 0;
    MPI_Iprobe(MPI_ANY_SOURCE, tag, MPI_COMM_WORLD, &flag, &st);
    if (flag) {
      msg = recv_message(st.MPI_SOURCE, tag, &st);
      return true;
    }
    poll_events();
    if (now() - start > timeout_s) return false;
    std::this_thread::yield();
  }
}

bool Coordinator::wait_until(const std::function<bool()>& cond, double timeout_s) {
  const double start = now();
  for (;;) {
    poll_events();
    if (cond()) return true;
    if (now() - start > timeout_s) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}

void Coordinator::on_node_dead(int rank, double t) {
  log_event("node_dead", rank, "");
  note("node " + std::to_string(rank) + " (zone " + zone_name(zone_of(rank)) +
       ") is DEAD: no heartbeat for more than " + fmt(kHeartbeatTimeoutMs / 1000.0, 0) + " s");
  // A repair that uses this node as source or target will never finish: cancel it now
  // (instead of waiting for the repair timeout) so it is retried with live nodes.
  for (auto it = repairs_.begin(); it != repairs_.end();) {
    if (it->second.source == rank || it->second.target == rank) {
      log_event("repair_cancelled", rank, it->second.hash.substr(0, 8));
      it = repairs_.erase(it);
    } else {
      ++it;
    }
  }
  repair_attempts_.clear();
  if (recovery_start_ < 0) recovery_start_ = t;
}

void Coordinator::on_node_alive(int rank, double) {
  log_event("node_alive", rank, "");
  note("node " + std::to_string(rank) + " (zone " + zone_name(zone_of(rank)) + ") is ALIVE again");
  repair_attempts_.clear();
}

void Coordinator::fail_repair(const Repair& r, const char* why) {
  ++repairs_failed_;
  repair_attempts_[r.hash]++;
  log_event("repair_failed", r.target, r.hash.substr(0, 8) + " " + why);
  note("repair of chunk " + r.hash.substr(0, 8) + " to node " + std::to_string(r.target) +
       " failed (" + why + "), will retry");
}

void Coordinator::handle_replica_ack(const std::vector<uint8_t>& msg) {
  MsgHeader h;
  std::memcpy(&h, msg.data(), kHeaderSize);
  auto it = repairs_.find(h.seq);
  if (it == repairs_.end()) return;  // late answer of a repair that already timed out
  Repair r = it->second;
  repairs_.erase(it);
  if (h.status == kOk) {
    add_replica(r.hash, r.target);
    ++repairs_done_;
    log_event("repair_done", r.target,
              r.hash.substr(0, 8) + " from=" + std::to_string(r.source) + " seconds=" +
                  fmt(now() - r.started, 3));
  } else {
    fail_repair(r, h.status == kNotFound ? "source has no copy" : "target rejected the copy");
  }
}

// Starts repairs for chunks that have fewer live copies than desired, fewest copies first.
void Coordinator::repair_tick(double t) {
  std::vector<uint32_t> expired;
  for (const auto& kv : repairs_)
    if (t - kv.second.started > kRepairTimeoutMs / 1000.0) expired.push_back(kv.first);
  for (uint32_t id : expired) {
    Repair r = repairs_[id];
    repairs_.erase(id);
    fail_repair(r, "timeout");
  }

  std::vector<NodeView> view = node_views();
  const int desired = desired_copies(view, kReplicationFactor);

  std::map<std::string, std::vector<int>> inflight;
  for (const auto& kv : repairs_) inflight[kv.second.hash].push_back(kv.second.target);

  std::vector<RepairNeed> needs;
  int unrepaired = 0;
  for (const auto& kv : chunks_) {
    const int live = live_copies(kv.second.replicas, view);
    if (live < 1 || live >= desired) continue;  // fine, or nothing left to copy from
    ++unrepaired;
    auto fi = inflight.find(kv.first);
    const int pending = fi == inflight.end() ? 0 : static_cast<int>(fi->second.size());
    if (live + pending >= desired) continue;
    auto at = repair_attempts_.find(kv.first);
    if (at != repair_attempts_.end() && at->second >= kMaxRepairAttempts) continue;
    needs.push_back({kv.first, live});
  }
  sort_repair_queue(needs);

  for (const RepairNeed& need : needs) {
    if (repairs_.size() >= static_cast<std::size_t>(kMaxConcurrentRepairs)) break;
    const ChunkInfo& ci = chunks_[need.hash];
    std::vector<int> holders = ci.replicas;
    for (int tgt : inflight[need.hash]) holders.push_back(tgt);
    const int target = choose_repair_target(holders, view);
    const int attempt = repair_attempts_.count(need.hash) ? repair_attempts_[need.hash] : 0;
    // Rotate the source (by request counter) so one node does not serve every repair copy.
    const int source = choose_repair_source(ci.replicas, view, attempt + static_cast<int>(next_seq_));
    if (target < 0 || source < 0) continue;

    const uint32_t seq = next_seq_++;
    MsgHeader h = make_header(need.hash, 0, seq);
    h.reserved = static_cast<uint32_t>(target);
    MPI_Send(&h, static_cast<int>(kHeaderSize), MPI_BYTE, source, kTagReplicate, MPI_COMM_WORLD);
    repairs_[seq] = Repair{need.hash, source, target, t};
    inflight[need.hash].push_back(target);
    for (auto& n : view)
      if (n.rank == target) n.load++;
    log_event("repair_start", target,
              need.hash.substr(0, 8) + " from=" + std::to_string(source) +
                  " live=" + std::to_string(need.live));
  }

  if (recovery_start_ >= 0 && repairs_.empty() && unrepaired == 0) {
    last_recovery_seconds_ = t - recovery_start_;
    log_event("recovered", -1, "seconds=" + fmt(last_recovery_seconds_, 3));
    note("recovered: every chunk is back to " + std::to_string(desired) + " live copies (" +
         fmt(last_recovery_seconds_, 1) + " s after the failure)");
    recovery_start_ = -1;
  }
  if (meta_dirty_ && repairs_.empty()) save_metadata();
}

void Coordinator::update_metrics(double t) {
  if (t - last_metric_t_ < 0.1) return;
  const double dt = t - last_metric_t_;
  last_metric_t_ = t;
  under_full_seconds_ += dt * cnt_under_full_;
  at_risk_seconds_ += dt * cnt_at_risk_;
  cnt_under_full_ = cnt_at_risk_ = 0;
  for (const auto& kv : chunks_) {
    const int live = live_count(kv.second);
    if (live < kReplicationFactor) ++cnt_under_full_;
    if (live < 2) ++cnt_at_risk_;
  }
}

void Coordinator::finish_repairs(double timeout_s) {
  if (!repairs_.empty()) wait_until([&] { return repairs_.empty(); }, timeout_s);
}

void Coordinator::drain_stray_messages() {
  const double end = now() + 0.1;
  const int tags[] = {kTagHeartbeat, kTagReplicaAck, kTagPutAck, kTagChunkData};
  while (now() < end) {
    for (int tag : tags) {
      int flag = 0;
      MPI_Status st;
      MPI_Iprobe(MPI_ANY_SOURCE, tag, MPI_COMM_WORLD, &flag, &st);
      if (flag) recv_message(st.MPI_SOURCE, tag, &st);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}

// ================================================================ failure simulation

void Coordinator::crash_node(int rank) {
  MsgHeader h = make_header(std::string(kHashLen, '0'), 0, 0, kCtlCrash);
  MPI_Send(&h, static_cast<int>(kHeaderSize), MPI_BYTE, rank, kTagControl, MPI_COMM_WORLD);
  simulated_crash_[static_cast<std::size_t>(rank)] = 1;
  log_event("crash_cmd", rank, "");
  note("sent CRASH to node " + std::to_string(rank));
}

void Coordinator::restore_node(int rank) {
  MsgHeader h = make_header(std::string(kHashLen, '0'), 0, 0, kCtlRestore);
  MPI_Send(&h, static_cast<int>(kHeaderSize), MPI_BYTE, rank, kTagControl, MPI_COMM_WORLD);
  simulated_crash_[static_cast<std::size_t>(rank)] = 0;
  log_event("restore_cmd", rank, "");
  note("sent RESTORE to node " + std::to_string(rank));
}

// ================================================================ PUT

bool Coordinator::put_file(const std::string& path, const std::string& name) {
  std::ifstream in(path, std::ios::binary | std::ios::ate);
  if (!in) {
    std::printf("error: cannot open '%s'\n", path.c_str());
    return false;
  }
  const uint64_t size = static_cast<uint64_t>(in.tellg());
  in.seekg(0);

  FileMeta fm;
  fm.size = size;
  if (auto it = files_.find(name); it != files_.end()) fm.version = it->second.version + 1;

  const std::size_t total = static_cast<std::size_t>((size + kChunkSize - 1) / kChunkSize);
  const double t_start = MPI_Wtime();
  double hash_time = 0;
  int timeouts = 0;
  std::size_t batch_index = 0;

  struct Staged {
    std::string hash;
    uint32_t size;
    std::vector<int> replicas;
  };
  std::vector<Staged> staged;  // committed only when the whole upload succeeds

  for (std::size_t first = 0; first < total; first += kBatchChunks, ++batch_index) {
    const int n = static_cast<int>(std::min<std::size_t>(kBatchChunks, total - first));

    // 1. Read the batch. Each buffer = [header placeholder][chunk bytes].
    std::vector<std::vector<uint8_t>> bufs(n);
    for (int i = 0; i < n; ++i) {
      uint64_t offset = (first + i) * uint64_t(kChunkSize);
      std::size_t len = static_cast<std::size_t>(std::min<uint64_t>(kChunkSize, size - offset));
      bufs[i].resize(kHeaderSize + len);
      in.read(reinterpret_cast<char*>(bufs[i].data() + kHeaderSize),
              static_cast<std::streamsize>(len));
      if (!in) {
        std::printf("error: read failed on '%s'\n", path.c_str());
        return false;
      }
    }

    // 2. Fingerprint all chunks of the batch in parallel (OpenMP).
    std::vector<std::string> hashes(n);
    double t0 = omp_get_wtime();
#pragma omp parallel for schedule(dynamic)
    for (int i = 0; i < n; ++i) {
      hashes[i] = sha256_hex(bufs[i].data() + kHeaderSize, bufs[i].size() - kHeaderSize);
    }
    hash_time += omp_get_wtime() - t0;

    if (before_batch_hook_) before_batch_hook_(batch_index);
    poll_events();  // let the failure detector see what happened while we were busy

    // 3. Choose live nodes (one per zone, more if zones are down) and send.
    const uint32_t base = next_seq_;
    next_seq_ += static_cast<uint32_t>(n);
    std::vector<uint64_t> pending(static_cast<std::size_t>(world_size_), 0);
    std::vector<std::vector<int>> targets(n);
    for (int i = 0; i < n; ++i) {
      targets[i] = place_chunk(pending);
      if (targets[i].empty()) {
        std::printf("error: no live storage nodes; upload aborted\n");
        return false;
      }
    }
    std::vector<MPI_Request> reqs;
    int expected_acks = 0;
    for (int i = 0; i < n; ++i) {
      MsgHeader h = make_header(hashes[i], static_cast<uint32_t>(bufs[i].size() - kHeaderSize),
                                base + static_cast<uint32_t>(i));
      std::memcpy(bufs[i].data(), &h, kHeaderSize);
      for (int r : targets[i]) {
        MPI_Request req;
        MPI_Isend(bufs[i].data(), static_cast<int>(bufs[i].size()), MPI_BYTE, r, kTagPutChunk,
                  MPI_COMM_WORLD, &req);
        reqs.push_back(req);
        ++expected_acks;
      }
    }

    // 4. Collect acknowledgements. A node that does not answer within the request timeout
    //    (crashed, not yet detected) simply does not count. Answers that belong to an older
    //    request (seq below `base`) are dropped.
    std::vector<std::vector<int>> acked(n);
    int received = 0;
    while (received < expected_acks) {
      MPI_Status st;
      std::vector<uint8_t> msg;
      if (!wait_message(kTagPutAck, kRequestTimeoutMs / 1000.0, msg, st)) break;
      if (msg.size() < kHeaderSize) continue;
      MsgHeader ack;
      std::memcpy(&ack, msg.data(), kHeaderSize);
      if (ack.seq < base || ack.seq >= base + static_cast<uint32_t>(n)) continue;  // stale
      ++received;
      if (ack.status == kOk) {
        acked[ack.seq - base].push_back(st.MPI_SOURCE);
      } else {
        std::printf("warning: node %d rejected a chunk (status %d)\n", st.MPI_SOURCE, ack.status);
      }
    }
    timeouts += expected_acks - received;
    MPI_Waitall(static_cast<int>(reqs.size()), reqs.data(), MPI_STATUSES_IGNORE);

    // 5. Write quorum: a chunk is committed when W of its replicas confirmed.
    for (int i = 0; i < n; ++i) {
      std::sort(acked[i].begin(), acked[i].end());
      const std::size_t need = std::min<std::size_t>(kWriteQuorum, targets[i].size());
      if (acked[i].size() < need) {
        std::printf("error: chunk %zu got %zu acks, needs %zu; upload aborted\n", first + i,
                    acked[i].size(), need);
        return false;
      }
      staged.push_back({hashes[i], static_cast<uint32_t>(bufs[i].size() - kHeaderSize), acked[i]});
    }
  }

  for (const Staged& s : staged) {
    chunks_[s.hash].size = s.size;
    for (int r : s.replicas) add_replica(s.hash, r);
    fm.chunks.push_back(s.hash);
  }
  const double elapsed = MPI_Wtime() - t_start;
  const std::size_t nchunks = fm.chunks.size();
  files_[name] = std::move(fm);
  save_metadata();
  std::printf("stored '%s': %.2f MB, %zu chunks, version %d, %.2f s (%.1f MB/s), hashing %.3f s "
              "on %d OpenMP threads",
              name.c_str(), mb(double(size)), nchunks, files_[name].version, elapsed,
              elapsed > 0 ? mb(double(size)) / elapsed : 0.0, hash_time, omp_get_max_threads());
  if (timeouts > 0) std::printf(", %d copy/copies did not answer in time", timeouts);
  std::printf("\n");
  return true;
}

// ================================================================ GET

// Asks one node for one chunk (used for fallbacks). Returns true only for a verified copy.
bool Coordinator::fetch_chunk(int rank, const std::string& hash, uint32_t size,
                              std::vector<uint8_t>& out) {
  const uint32_t seq = next_seq_++;
  MsgHeader req = make_header(hash, 0, seq);
  MPI_Send(&req, static_cast<int>(kHeaderSize), MPI_BYTE, rank, kTagGetChunk, MPI_COMM_WORLD);
  const double start = now();
  for (;;) {
    const double left = kRequestTimeoutMs / 1000.0 - (now() - start);
    if (left <= 0) return false;
    MPI_Status st;
    std::vector<uint8_t> msg;
    if (!wait_message(kTagChunkData, left, msg, st)) return false;
    if (msg.size() < kHeaderSize) continue;
    MsgHeader h;
    std::memcpy(&h, msg.data(), kHeaderSize);
    if (h.seq != seq || st.MPI_SOURCE != rank) continue;  // stale answer of an older request
    if (h.status != kOk) return false;
    out.assign(msg.begin() + kHeaderSize, msg.end());
    return out.size() == size && sha256_hex(out.data(), out.size()) == hash;
  }
}

bool Coordinator::get_file(const std::string& name, const std::string& out_path,
                           GetStats& stats) {
  auto it = files_.find(name);
  if (it == files_.end()) {
    std::printf("error: no such file '%s'\n", name.c_str());
    return false;
  }
  const FileMeta& fm = it->second;
  std::ofstream out(out_path, std::ios::binary | std::ios::trunc);
  if (!out) {
    std::printf("error: cannot write '%s'\n", out_path.c_str());
    return false;
  }

  const double t_start = MPI_Wtime();
  const std::size_t total = fm.chunks.size();

  struct Reply {
    int src = 0;
    uint32_t idx = 0;  // position inside the batch
    int32_t status = kOk;
    std::vector<uint8_t> data;
    char valid = 0;
  };

  for (std::size_t first = 0; first < total; first += kBatchChunks) {
    const int n = static_cast<int>(std::min<std::size_t>(kBatchChunks, total - first));

    // 1. Plan: which live replicas to ask (R of them; the start rotates to spread the load).
    std::vector<std::vector<int>> live(n), asked(n);
    std::vector<const ChunkInfo*> infos(n);
    for (int i = 0; i < n; ++i) {
      const std::string& hash = fm.chunks[first + i];
      infos[i] = &chunks_.at(hash);
      for (int r : infos[i]->replicas)
        if (tracker_.alive(r)) live[i].push_back(r);
      if (live[i].empty()) {
        std::printf("error: chunk %zu of '%s' is unavailable (every node holding it is down)\n",
                    first + i, name.c_str());
        return false;
      }
      if (live[i].size() == 1) ++stats.degraded;
    }

    const uint32_t base = next_seq_;
    next_seq_ += static_cast<uint32_t>(n);
    std::vector<MsgHeader> hdrs;
    hdrs.reserve(static_cast<std::size_t>(n) * kReadQuorum);
    std::vector<MPI_Request> reqs;
    int expected = 0;
    for (int i = 0; i < n; ++i) {
      const std::size_t m = live[i].size();
      for (std::size_t k = 0; k < std::min<std::size_t>(kReadQuorum, m); ++k) {
        int r = live[i][(first + i + k) % m];
        asked[i].push_back(r);
        hdrs.push_back(make_header(fm.chunks[first + i], 0, base + static_cast<uint32_t>(i)));
        MPI_Request req;
        MPI_Isend(&hdrs.back(), static_cast<int>(kHeaderSize), MPI_BYTE, r, kTagGetChunk,
                  MPI_COMM_WORLD, &req);
        reqs.push_back(req);
        ++expected;
      }
    }

    // 2. Receive replies; a node that stays silent for the request timeout is skipped.
    std::vector<Reply> replies;
    while (static_cast<int>(replies.size()) < expected) {
      MPI_Status st;
      std::vector<uint8_t> msg;
      if (!wait_message(kTagChunkData, kRequestTimeoutMs / 1000.0, msg, st)) break;
      if (msg.size() < kHeaderSize) continue;
      MsgHeader h;
      std::memcpy(&h, msg.data(), kHeaderSize);
      if (h.seq < base || h.seq >= base + static_cast<uint32_t>(n)) continue;  // stale
      Reply rp;
      rp.src = st.MPI_SOURCE;
      rp.idx = h.seq - base;
      rp.status = h.status;
      rp.data.assign(msg.begin() + kHeaderSize, msg.end());
      replies.push_back(std::move(rp));
    }
    stats.timeouts += expected - static_cast<int>(replies.size());
    MPI_Waitall(static_cast<int>(reqs.size()), reqs.data(), MPI_STATUSES_IGNORE);

    // 3. Verify every received copy against its SHA-256 in parallel (OpenMP).
    const int got = static_cast<int>(replies.size());
#pragma omp parallel for schedule(dynamic)
    for (int k = 0; k < got; ++k) {
      Reply& rp = replies[k];
      if (rp.status != kOk) continue;
      const ChunkInfo& ci = *infos[rp.idx];
      rp.valid = rp.data.size() == ci.size &&
                 sha256_hex(rp.data.data(), rp.data.size()) == fm.chunks[first + rp.idx];
    }

    // 4. Pick one valid copy per chunk; fall back to the other live replicas if needed.
    std::vector<const Reply*> chosen(n, nullptr);
    for (const Reply& rp : replies) {
      if (!rp.valid) {
        ++stats.bad_replicas;
      } else if (!chosen[rp.idx]) {
        chosen[rp.idx] = &rp;
      }
    }
    std::vector<std::vector<uint8_t>> fallback_data(n);
    for (int i = 0; i < n; ++i) {
      if (chosen[i]) continue;
      bool ok = false;
      for (int r : live[i]) {
        if (std::find(asked[i].begin(), asked[i].end(), r) != asked[i].end()) continue;
        if (fetch_chunk(r, fm.chunks[first + i], infos[i]->size, fallback_data[i])) {
          ok = true;
          ++stats.fallbacks;
          break;
        }
        ++stats.bad_replicas;
      }
      if (!ok) {
        std::printf("error: chunk %zu of '%s' is unrecoverable (no valid live replica)\n",
                    first + i, name.c_str());
        return false;
      }
    }

    // 5. Write the chunks to the output file in order.
    for (int i = 0; i < n; ++i) {
      const std::vector<uint8_t>& d = chosen[i] ? chosen[i]->data : fallback_data[i];
      out.write(reinterpret_cast<const char*>(d.data()), static_cast<std::streamsize>(d.size()));
    }
  }

  out.flush();
  stats.seconds = MPI_Wtime() - t_start;
  return static_cast<bool>(out);
}

// ================================================================ info commands

void Coordinator::list_files() const {
  if (files_.empty()) {
    std::printf("(no files stored)\n");
    return;
  }
  std::printf("%-30s %12s %7s %4s\n", "name", "size", "chunks", "ver");
  for (const auto& [name, fm] : files_) {
    std::printf("%-30s %12llu %7zu %4d\n", name.c_str(), (unsigned long long)fm.size,
                fm.chunks.size(), fm.version);
  }
}

void Coordinator::print_status() const {
  std::map<int, uint64_t> bytes;
  for (const auto& kv : chunks_)
    for (int r : kv.second.replicas) bytes[r] += kv.second.size;
  std::printf("%d storage node(s), %zu file(s), %zu unique chunk(s), data dir '%s'\n",
              world_size_ - 1, files_.size(), chunks_.size(), data_dir_.c_str());
  std::printf("%-6s %-5s %8s %10s\n", "rank", "zone", "chunks", "MB");
  for (int r = 1; r < world_size_; ++r) {
    auto cit = node_chunks_.find(r);
    std::printf("%-6d %-5c %8llu %10.2f\n", r, zone_name(zone_of(r)),
                (unsigned long long)(cit == node_chunks_.end() ? 0 : cit->second),
                mb(double(bytes[r])));
  }
}

void Coordinator::print_nodes() {
  poll_events();
  const double t = now();
  std::printf("%-6s %-5s %-7s %-16s %8s\n", "rank", "zone", "state", "last heartbeat", "chunks");
  for (int r = 1; r < world_size_; ++r) {
    char age[32];
    std::snprintf(age, sizeof(age), "%.1f s ago", tracker_.age(r, t));
    std::printf("%-6d %-5c %-7s %-16s %8llu%s\n", r, zone_name(zone_of(r)),
                tracker_.alive(r) ? "ALIVE" : "DEAD", age, (unsigned long long)node_chunks_[r],
                simulated_crash_[static_cast<std::size_t>(r)] ? "   (crash simulated)" : "");
  }
}

void Coordinator::print_health() {
  poll_events();
  int alive = 0;
  for (int r = 1; r < world_size_; ++r) alive += tracker_.alive(r) ? 1 : 0;
  int full = 0, two = 0, one = 0, zero = 0;
  for (const auto& kv : chunks_) {
    const int live = live_count(kv.second);
    if (live >= kReplicationFactor) ++full;
    else if (live == 2) ++two;
    else if (live == 1) ++one;
    else ++zero;
  }
  const int waiting = unrepaired_chunks();
  std::printf("nodes alive: %d of %d    unique chunks: %zu\n", alive, world_size_ - 1,
              chunks_.size());
  std::printf("  chunks with %d+ live copies : %d\n", kReplicationFactor, full);
  std::printf("  chunks with 2 live copies  : %d\n", two);
  std::printf("  chunks with 1 live copy    : %d   (at risk)\n", one);
  std::printf("  chunks with 0 live copies  : %d   (unavailable: every holder is down)\n", zero);
  std::printf("repairs: %zu in flight, %d chunk(s) still below target, %d done, %d failed\n",
              repairs_.size(), waiting, repairs_done_, repairs_failed_);
  std::printf("chunk-seconds below %d live copies: %.1f    below 2 live copies: %.1f\n",
              kReplicationFactor, under_full_seconds_, at_risk_seconds_);
  if (last_recovery_seconds_ >= 0)
    std::printf("last full recovery: %.1f s after the failure\n", last_recovery_seconds_);
  else
    std::printf("last full recovery: -\n");
}

// ================================================================ self test

int Coordinator::selftest(int megabytes) {
  int failed = 0;
  auto report = [&](bool ok, const std::string& what) {
    std::printf("  [%s] %s\n", ok ? " ok " : "FAIL", what.c_str());
    if (!ok) ++failed;
  };

  fs::path tmp = fs::path(data_dir_) / "tmp";
  fs::create_directories(tmp);
  const std::string src = (tmp / "selftest.bin").string();
  const std::string dst = (tmp / "selftest.out").string();

  // Deterministic pseudo-random data; the extra bytes make the last chunk partial.
  const std::size_t size = std::size_t(megabytes) * kChunkSize + 12345;
  write_random_file(src, size, 42);
  std::printf("selftest: %.2f MB file on %d storage node(s)\n", mb(double(size)), world_size_ - 1);

  report(put_file(src, "selftest.bin"), "upload (W=2 quorum)");
  const FileMeta& fm = files_["selftest.bin"];

  if (world_size_ == kNumStorageNodes + 1) {
    bool three = true, zones_ok = true;
    for (const auto& h : fm.chunks) {
      const ChunkInfo& c = chunks_[h];
      three = three && c.replicas.size() >= std::size_t(kReplicationFactor);
      int seen = 0;
      for (int r : c.replicas) seen |= 1 << zone_of(r);
      zones_ok = zones_ok && seen == 0b111;
    }
    report(three, "every chunk has at least 3 replicas");
    report(zones_ok, "the replicas cover all 3 zones");
  }

  GetStats s1;
  bool ok = get_file("selftest.bin", dst, s1);
  report(ok && files_equal(src, dst), "download is byte-identical to the original");
  std::printf("  download: %.2f s (%.1f MB/s)\n", s1.seconds,
              s1.seconds > 0 ? mb(double(size)) / s1.seconds : 0.0);
  report(s1.bad_replicas == 0, "no damaged replicas on a clean read");

  // Damage one stored replica of the first chunk and read again
  // (only meaningful when the chunk has another copy to fall back on).
  if (!fm.chunks.empty() && chunks_[fm.chunks.front()].replicas.size() >= 2) {
    const std::string& h0 = fm.chunks.front();
    // The first read request of chunk 0 goes to replicas[0], so damage that copy.
    int victim = chunks_[h0].replicas[0];
    fs::path file = fs::path(data_dir_) / ("node_" + std::to_string(victim)) / (h0 + ".chunk");
    {
      std::fstream f(file, std::ios::in | std::ios::out | std::ios::binary);
      char byte = 0;
      f.seekg(0);
      f.read(&byte, 1);
      byte = static_cast<char>(byte ^ 0xFF);
      f.seekp(0);
      f.write(&byte, 1);
    }
    std::printf("  damaged the copy of chunk 0 on node %d\n", victim);

    GetStats s2;
    std::remove(dst.c_str());
    ok = get_file("selftest.bin", dst, s2);
    report(ok && files_equal(src, dst), "download still correct with one damaged replica");
    report(s2.bad_replicas >= 1, "damaged replica was detected by its SHA-256");
  }

  std::remove(dst.c_str());
  std::remove(src.c_str());
  std::printf(failed ? "SELFTEST FAILED (%d check(s))\n" : "SELFTEST PASSED\n", failed);
  return failed ? 1 : 0;
}

// ================================================================ fault test

int Coordinator::faulttest(int megabytes) {
  if (world_size_ != kNumStorageNodes + 1) {
    std::printf("faulttest needs all %d processes (run with mpiexec -n %d)\n", kNumStorageNodes + 1,
                kNumStorageNodes + 1);
    return 2;
  }
  int failed = 0;
  auto report = [&](bool ok, const std::string& what) {
    std::printf("  [%s] %s\n", ok ? " ok " : "FAIL", what.c_str());
    std::fflush(stdout);
    if (!ok) ++failed;
  };

  fs::path tmp = fs::path(data_dir_) / "tmp";
  fs::create_directories(tmp);
  auto tpath = [&](const char* n) { return (tmp / n).string(); };
  const std::string src_a = tpath("fault_a.src"), src_b = tpath("fault_b.src"),
                    src_d = tpath("fault_d.src"), out = tpath("fault.out");
  write_random_file(src_a, std::size_t(megabytes) * kChunkSize + 777, 43);
  write_random_file(src_b, 4 * kChunkSize + 5, 44);
  write_random_file(src_d, 40 * kChunkSize + 99, 45);  // two batches: a crash can hit the second

  auto all_alive = [&](const std::vector<int>& ranks) {
    for (int r : ranks)
      if (!tracker_.alive(r)) return false;
    return true;
  };
  std::vector<int> every_node;
  for (int r = 1; r < world_size_; ++r) every_node.push_back(r);

  auto download_ok = [&](const std::string& name, const std::string& src) {
    GetStats st;
    bool ok = get_file(name, out, st) && files_equal(src, out);
    std::remove(out.c_str());
    return ok;
  };
  // Every chunk of `name` has at least `want` live copies (and, if `zones`, in as many
  // different zones as there are zones with a live node, up to 3).
  auto copies_ok = [&](const std::string& name, int want, bool zones) {
    std::set<int> alive_zones;
    for (int r = 1; r < world_size_; ++r)
      if (tracker_.alive(r)) alive_zones.insert(zone_of(r));
    for (const auto& h : files_[name].chunks) {
      const ChunkInfo& ci = chunks_[h];
      if (live_count(ci) < want) return false;
      if (zones) {
        std::set<int> z;
        for (int r : ci.replicas)
          if (tracker_.alive(r)) z.insert(zone_of(r));
        if (z.size() < std::min<std::size_t>(3, alive_zones.size())) return false;
      }
    }
    return true;
  };
  // Crash the nodes and wait until the failure detector declares all of them dead.
  auto crash_and_detect = [&](const std::vector<int>& ranks) {
    const double t0 = now();
    for (int r : ranks) crash_node(r);
    bool ok = wait_until(
        [&] {
          for (int r : ranks)
            if (tracker_.alive(r)) return false;
          return true;
        },
        10.0);
    return ok ? now() - t0 : -1.0;
  };
  auto restore_and_wait = [&](const std::vector<int>& ranks) {
    for (int r : ranks) restore_node(r);
    return wait_until([&] { return all_alive(ranks); }, 8.0);
  };
  auto wait_repaired = [&]() {
    const double t0 = now();
    bool ok = wait_until([&] { return fully_repaired(); }, 60.0);
    return ok ? now() - t0 : -1.0;
  };

  std::printf("faulttest: %d MB main file, simulated crashes of storage nodes\n", megabytes);
  report(put_file(src_a, "fault_a.bin"), "upload fault_a.bin");
  report(all_alive(every_node) && copies_ok("fault_a.bin", 3, true),
         "every chunk has 3 live copies in 3 zones");

  std::printf("-- 1. one node crashes (node 3, zone B)\n");
  double d = crash_and_detect({3});
  report(d >= 1.9 && d <= 4.5,
         "node 3 declared dead after " + fmt(d, 1) + " s (3 s after its last heartbeat)");
  report(download_ok("fault_a.bin", src_a), "download is correct while node 3 is down");
  report(put_file(src_b, "fault_b.bin"), "upload works while node 3 is down");
  double rt = wait_repaired();
  report(rt >= 0 && copies_ok("fault_a.bin", 3, true) && copies_ok("fault_b.bin", 3, true),
         "automatic repair: every chunk back to 3 live copies in 3 zones (" + fmt(rt, 1) + " s)");
  report(restore_and_wait({3}) && download_ok("fault_a.bin", src_a),
         "node 3 restored, download correct");

  std::printf("-- 2. two nodes in different zones crash (nodes 1 and 4)\n");
  d = crash_and_detect({1, 4});
  report(d >= 0, "both declared dead");
  rt = wait_repaired();
  report(rt >= 0 && copies_ok("fault_a.bin", 3, true) && copies_ok("fault_b.bin", 3, true),
         "repair: 3 live copies in 3 zones again (" + fmt(rt, 1) + " s)");
  report(download_ok("fault_a.bin", src_a), "download correct");
  report(restore_and_wait({1, 4}), "nodes 1 and 4 restored");

  std::printf("-- 3. zones B and C lose power (nodes 3, 4, 5, 6): only zone A is left\n");
  d = crash_and_detect({3, 4, 5, 6});
  report(d >= 0, "four nodes declared dead");
  rt = wait_repaired();
  report(rt >= 0 && copies_ok("fault_a.bin", 2, false) && copies_ok("fault_b.bin", 2, false),
         "repair: every chunk has 2 live copies, both in zone A (" + fmt(rt, 1) + " s)");
  report(download_ok("fault_a.bin", src_a), "download works from zone A alone");
  report(put_file(src_b, "fault_c.bin") && copies_ok("fault_c.bin", 2, false),
         "upload works with only zone A (2 copies, W=2)");
  report(restore_and_wait({3, 4, 5, 6}), "zones B and C back");

  std::printf("-- 4. a node crashes in the middle of an upload (node 5)\n");
  before_batch_hook_ = [&](std::size_t batch) {
    if (batch == 1) crash_node(5);
  };
  const double u0 = now();
  bool up_ok = put_file(src_d, "fault_d.bin");
  const double up_s = now() - u0;
  before_batch_hook_ = nullptr;
  report(up_ok, "upload completes although node 5 crashed (" + fmt(up_s, 1) + " s)");
  bool without5 = up_ok;
  if (up_ok) {
    const auto& hs = files_["fault_d.bin"].chunks;
    for (std::size_t i = kBatchChunks; i < hs.size(); ++i) {
      const auto& rep = chunks_[hs[i]].replicas;
      if (std::find(rep.begin(), rep.end(), 5) != rep.end()) without5 = false;
      if (rep.size() < 2) without5 = false;
    }
  }
  report(without5, "chunks written after the crash have 2 copies, none on node 5");
  report(up_ok && download_ok("fault_d.bin", src_d), "download of fault_d.bin correct");
  rt = wait_repaired();
  report(rt >= 0 && copies_ok("fault_d.bin", 3, true),
         "repair: every chunk of fault_d.bin back to 3 live copies (" + fmt(rt, 1) + " s)");
  report(restore_and_wait({5}), "node 5 restored");

  std::printf("final state:\n");
  print_health();
  std::remove(src_a.c_str());
  std::remove(src_b.c_str());
  std::remove(src_d.c_str());
  std::printf(failed ? "FAULTTEST FAILED (%d check(s))\n" : "FAULTTEST PASSED\n", failed);
  return failed ? 1 : 0;
}

// ================================================================ shell

bool Coordinator::execute(const std::vector<std::string>& a, int& rc) {
  rc = 0;
  if (a.empty()) return true;
  const std::string& cmd = a[0];
  auto node_arg = [&](int& rank) {
    rank = a.size() >= 2 ? std::atoi(a[1].c_str()) : 0;
    if (rank < 1 || rank >= world_size_) {
      std::printf("error: give a storage node rank between 1 and %d\n", world_size_ - 1);
      return false;
    }
    return true;
  };

  if (cmd == "quit" || cmd == "exit") return false;

  if (cmd == "help") {
    std::printf("commands:\n"
                "  put <path> [name]     store a file (name defaults to the file name)\n"
                "  get <name> <out>      download a file\n"
                "  ls                    list stored files\n"
                "  status                per-node chunk counts\n"
                "  nodes                 node states (ALIVE/DEAD) and last heartbeat\n"
                "  health                live-copy histogram, repairs, chunk-seconds\n"
                "  crash <rank>          simulate a node failure\n"
                "  restore <rank>        bring a crashed node back\n"
                "  wait <seconds>        keep running (heartbeats, repairs) for a while\n"
                "  selftest [MB]         upload/download/corruption check (default 16 MB)\n"
                "  faulttest [MB]        crash/repair scenarios, needs 7 processes (default 16 MB)\n"
                "  quit\n");
  } else if (cmd == "put" && a.size() >= 2) {
    std::string name = a.size() >= 3 ? a[2] : fs::path(a[1]).filename().string();
    rc = put_file(a[1], name) ? 0 : 1;
  } else if (cmd == "get" && a.size() >= 3) {
    GetStats st;
    if (get_file(a[1], a[2], st)) {
      uint64_t sz = files_[a[1]].size;
      std::printf("downloaded '%s' -> %s: %.2f MB in %.2f s (%.1f MB/s), %d damaged replica(s) "
                  "skipped",
                  a[1].c_str(), a[2].c_str(), mb(double(sz)), st.seconds,
                  st.seconds > 0 ? mb(double(sz)) / st.seconds : 0.0, st.bad_replicas);
      if (st.timeouts) std::printf(", %d timeout(s)", st.timeouts);
      if (st.degraded) std::printf(", %d chunk(s) read from a single live copy", st.degraded);
      std::printf("\n");
    } else {
      rc = 1;
    }
  } else if (cmd == "ls") {
    list_files();
  } else if (cmd == "status") {
    print_status();
  } else if (cmd == "nodes") {
    print_nodes();
  } else if (cmd == "health") {
    print_health();
  } else if (cmd == "crash") {
    int r = 0;
    if (node_arg(r)) crash_node(r); else rc = 2;
  } else if (cmd == "restore") {
    int r = 0;
    if (node_arg(r)) restore_node(r); else rc = 2;
  } else if (cmd == "wait") {
    double s = a.size() >= 2 ? std::atof(a[1].c_str()) : 1.0;
    wait_until([] { return false; }, s);
  } else if (cmd == "selftest") {
    int m = a.size() >= 2 ? std::max(1, std::atoi(a[1].c_str())) : 16;
    rc = selftest(m);
  } else if (cmd == "faulttest") {
    int m = a.size() >= 2 ? std::max(1, std::atoi(a[1].c_str())) : 16;
    rc = faulttest(m);
  } else {
    std::printf("unknown or incomplete command '%s' (try: help)\n", cmd.c_str());
    rc = 2;
  }
  std::fflush(stdout);
  return true;
}

void Coordinator::shutdown_nodes() {
  for (int r = 1; r < world_size_; ++r) {
    MPI_Send(nullptr, 0, MPI_BYTE, r, kTagShutdown, MPI_COMM_WORLD);
  }
}

int Coordinator::run(const std::vector<std::string>& command, const std::string& script_path) {
  auto iq = std::make_shared<InputQueue>();
  bool interactive = false, echo = false;

  if (!command.empty()) {
    iq->q.push_back(command);
    iq->eof = true;
  } else if (!script_path.empty()) {
    std::ifstream f(script_path);
    if (!f) {
      std::printf("error: cannot open script '%s'\n", script_path.c_str());
      shutdown_nodes();
      return 2;
    }
    std::string line;
    while (std::getline(f, line)) {
      auto args = tokenize(line);
      if (args.empty() || args[0][0] == '#') continue;
      iq->q.push_back(std::move(args));
    }
    iq->eof = true;
    echo = true;
  } else {
    interactive = true;
    std::printf("ShardVault coordinator, %d storage nodes. Type 'help'.\nsv> ", world_size_ - 1);
    std::fflush(stdout);
    std::thread(reader_thread, iq).detach();
  }

  int rc = 0;
  for (;;) {
    poll_events();

    std::vector<std::string> args;
    bool have = false, finished = false;
    {
      std::lock_guard<std::mutex> lock(iq->m);
      if (!iq->q.empty()) {
        args = std::move(iq->q.front());
        iq->q.pop_front();
        have = true;
      } else if (iq->eof) {
        finished = true;
      }
    }

    if (have) {
      if (echo) std::printf("sv> %s\n", join(args).c_str());
      int r = 0;
      bool keep_going = execute(args, r);
      if (r != 0 && rc == 0) rc = r;
      if (!keep_going) break;
      if (interactive) {
        std::printf("sv> ");
        std::fflush(stdout);
      }
    } else if (finished) {
      break;
    } else {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  finish_repairs(15.0);  // never leave a half-finished copy behind
  if (meta_dirty_) save_metadata();
  log_event("coordinator_stop", -1, "");
  shutdown_nodes();
  drain_stray_messages();
  return rc;
}

}  // namespace shardvault
