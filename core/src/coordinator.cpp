#include "shardvault/coordinator.hpp"

#include <mpi.h>
#include <omp.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <ctime>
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

// Marks a long operation (put/get) as running: nothing is trimmed meanwhile.
struct BusyGuard {
  int& n;
  explicit BusyGuard(int& counter) : n(counter) { ++n; }
  ~BusyGuard() { --n; }
};

// "A", "b" ... -> 0..2, or -1.
int parse_zone(const std::string& s) {
  if (s.size() != 1) return -1;
  const int z = std::toupper(static_cast<unsigned char>(s[0])) - 'A';
  return z >= 0 && z < kNumZones ? z : -1;
}

bool parse_number(const std::string& s, double& out) {
  char* end = nullptr;
  out = std::strtod(s.c_str(), &end);
  return end != s.c_str() && *end == '\0' && std::isfinite(out);
}

// Next wall-clock occurrence of HH:MM (today if still ahead, otherwise tomorrow).
bool parse_clock(const std::string& s, double now_wall, double& out) {
  int h = 0, m = 0;
  char extra = 0;
  if (std::sscanf(s.c_str(), "%d:%d%c", &h, &m, &extra) != 2 || h < 0 || h > 23 || m < 0 || m > 59)
    return false;
  std::time_t t = static_cast<std::time_t>(now_wall);
  std::tm tm = *std::localtime(&t);
  tm.tm_hour = h;
  tm.tm_min = m;
  tm.tm_sec = 0;
  tm.tm_isdst = -1;
  double at = static_cast<double>(std::mktime(&tm));
  if (at <= now_wall) at += 24 * 3600;
  out = at;
  return true;
}

std::string clock_text(double wall) {
  std::time_t t = static_cast<std::time_t>(wall);
  char buf[16];
  std::strftime(buf, sizeof(buf), "%H:%M:%S", std::localtime(&t));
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
  power_off_.assign(static_cast<std::size_t>(world_size_), 0);
  planned_off_.assign(static_cast<std::size_t>(world_size_), 0);
  leaving_.assign(static_cast<std::size_t>(world_size_), 0);
  load_metadata();
  tracker_.start(0.0);
  schedule_.load((fs::path(data_dir_) / "schedule.json").string());
  schedule_.prune(wall_now());  // cuts that are over are forgotten

  fs::path ev = fs::path(data_dir_) / "events.csv";
  bool fresh = !fs::exists(ev) || fs::file_size(ev) == 0;
  events_.open(ev, std::ios::app);
  if (fresh) events_ << "time_s,event,node,detail\n";
  log_event("coordinator_start", -1, "nodes=" + std::to_string(world_size_ - 1));
}

double Coordinator::now() const {
  return std::chrono::duration<double>(Clock::now() - t0_).count();
}

double Coordinator::wall_now() const {
  return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}

void Coordinator::save_schedule() {
  schedule_.save((fs::path(data_dir_) / "schedule.json").string());
}

void Coordinator::log_event(const std::string& event, int node, const std::string& detail) {
  events_ << std::fixed << std::setprecision(3) << now() << "," << event << "," << node << ","
          << detail << "\n";
  events_.flush();
  event_ring_.push_back({next_event_id_++, now(), event, node, detail});
  if (event_ring_.size() > 500) event_ring_.pop_front();
}

void Coordinator::errorf(const char* fmt, ...) {
  char buf[1024];
  va_list ap;
  va_start(ap, fmt);
  std::vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  std::fputs(buf, stdout);
  std::string m = buf;
  if (m.rfind("error: ", 0) == 0) m.erase(0, 7);
  while (!m.empty() && (m.back() == '\n' || m.back() == '\r')) m.pop_back();
  last_error_ = m;
}

void Coordinator::note(const std::string& message) {
  std::printf("[%7.2fs] %s\n", now(), message.c_str());
  std::fflush(stdout);
}

// ================================================================ metadata

// Two identical copies are kept, so that one damaged file does not lose the list of files. If both are
// unreadable the program must not start with an empty list: the next save would destroy what is left.
void Coordinator::load_metadata() {
  const std::string main = (fs::path(data_dir_) / "metadata.json").string(), copy = main + ".bak";
  if (read_metadata(main)) {
    meta_found_ = true;
    return;
  }
  const bool damaged = fs::exists(main);
  if (read_metadata(copy)) {
    std::fprintf(stderr, "warning: metadata.json is %s; using the second copy metadata.json.bak\n",
                 damaged ? "damaged (kept as metadata.json.damaged)" : "missing");
    std::error_code ec;
    if (damaged) fs::rename(main, main + ".damaged", ec);
    meta_found_ = true;
    meta_dirty_ = true;  // writes metadata.json again
  } else if (damaged || fs::exists(copy)) {
    meta_error_ = "metadata.json and metadata.json.bak in '" + data_dir_ + "' cannot be read";
  }
}

bool Coordinator::read_metadata(const std::string& path) {
  std::ifstream in(path);
  if (!in) return false;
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
    return true;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "warning: could not read %s (%s)\n", path.c_str(), e.what());
    files_.clear();
    chunks_.clear();
    return false;
  }
}

bool Coordinator::save_metadata() {
  json files = json::object();
  for (const auto& [name, fm] : files_) {
    files[name] = {{"size", fm.size}, {"version", fm.version}, {"chunks", fm.chunks}};
  }
  json chunks = json::object();
  for (const auto& [hash, ci] : chunks_) {
    chunks[hash] = {{"size", ci.size}, {"replicas", ci.replicas}};
  }
  json j = {{"format", 2}, {"files", files}, {"chunks", chunks}};
  const std::string text = j.dump(1);
  bool ok = true;
  for (const char* name : {"metadata.json", "metadata.json.bak"}) {
    const fs::path file = fs::path(data_dir_) / name;
    fs::path tmp = file;
    tmp += ".tmp";
    {
      std::ofstream out(tmp, std::ios::trunc);
      out << text;
      out.flush();
      ok = ok && out;
    }
    std::error_code ec;
    if (ok) fs::rename(tmp, file, ec);  // a half-written file never replaces a good one
    ok = ok && !ec;
  }
  if (!ok && !meta_save_failed_) {
    log_event("metadata_not_saved", -1, "");
    note("WARNING: could not write metadata.json (disk full?); trying again");
  }
  meta_save_failed_ = !ok;
  meta_dirty_ = !ok;
  return ok;
}

// ================================================================ copies on the nodes' disks

void Coordinator::send_delete(const std::string& hash, int rank) {
  MsgHeader h = make_header(hash, 0, 0);
  MPI_Send(&h, static_cast<int>(kHeaderSize), MPI_BYTE, rank, kTagDelete, MPI_COMM_WORLD);
}

// A copy that turned out to be damaged or missing no longer counts. The repair engine then sees too few
// copies and makes a new one from a good copy. The last known copy is never forgotten.
void Coordinator::drop_bad_copy(const std::string& hash, int rank) {
  auto it = chunks_.find(hash);
  if (it == chunks_.end() || it->second.replicas.size() < 2) return;
  std::vector<int>& reps = it->second.replicas;
  auto pos = std::find(reps.begin(), reps.end(), rank);
  if (pos == reps.end()) return;
  reps.erase(pos);
  if (node_chunks_[rank] > 0) node_chunks_[rank]--;
  repair_attempts_.erase(hash);
  meta_dirty_ = true;
  send_delete(hash, rank);
  log_event("bad_copy", rank, hash.substr(0, 8));
  note("the copy of chunk " + hash.substr(0, 8) + " on node " + std::to_string(rank) +
       " is damaged or missing; it will be made again");
}

// Forgets the chunks in `hashes` that no file uses any more and deletes their copies. The metadata is
// written first: if we stop in between, stray files are left (deleted later through the inventory),
// never a file with missing chunks. Nodes that are down lose their copies when they come back.
int Coordinator::release_chunks(const std::vector<std::string>& hashes) {
  std::set<std::string> still_used;
  for (const auto& kv : files_) still_used.insert(kv.second.chunks.begin(), kv.second.chunks.end());

  std::vector<std::pair<std::string, int>> copies;
  int freed = 0;
  for (const std::string& h : hashes) {
    auto ci = chunks_.find(h);
    if (ci == chunks_.end() || still_used.count(h)) continue;
    for (int r : ci->second.replicas) {
      if (node_chunks_[r] > 0) node_chunks_[r]--;
      if (r < world_size_) copies.emplace_back(h, r);
    }
    chunks_.erase(ci);
    repair_attempts_.erase(h);
    for (auto rp = repairs_.begin(); rp != repairs_.end();)  // a late REPLICA_ACK is then ignored
      rp = rp->second.hash == h ? repairs_.erase(rp) : std::next(rp);
    ++freed;
  }
  if (save_metadata())
    for (const auto& [h, r] : copies) send_delete(h, r);
  return freed;
}

void Coordinator::read_inventory(int rank, const std::vector<uint8_t>& msg) {
  std::vector<std::string>& ids = inventories_[rank];
  ids.clear();
  for (std::size_t at = kHeaderSize; at + kHashLen <= msg.size(); at += kHashLen)
    ids.emplace_back(reinterpret_cast<const char*>(msg.data()) + at, kHashLen);
}

void Coordinator::delete_unknown_copies() {
  for (const auto& [rank, ids] : inventories_) {
    int n = 0;
    for (const std::string& h : ids) {
      auto it = chunks_.find(h);
      if (it != chunks_.end() &&
          std::find(it->second.replicas.begin(), it->second.replicas.end(), rank) != it->second.replicas.end())
        continue;
      send_delete(h, rank);
      ++n;
    }
    if (n > 0) log_event("strays_deleted", rank, "copies=" + std::to_string(n));
  }
  inventories_.clear();
}

// Every node reports its chunks once at start. If the nodes hold chunks but there is no usable metadata,
// starting anyway would treat all of them as unknown and delete them.
bool Coordinator::nodes_ready() {
  std::size_t held = 0;
  for (int r = 1; r < world_size_; ++r) {
    MPI_Status st;
    read_inventory(r, recv_message(r, kTagInventory, &st));
    held += inventories_[r].size();
  }
  if (meta_error_.empty() && !meta_found_ && held > 0)
    meta_error_ = "the nodes hold " + std::to_string(held) + " chunk copies but there is no metadata.json in '" +
                  data_dir_ + "'";
  if (meta_error_.empty()) return true;
  std::printf("error: %s; not starting, so that nothing is lost.\n"
              "       Put a good metadata.json back, or use another --data-dir.\n", meta_error_.c_str());
  return false;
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
    NodeView n;
    n.rank = r;
    n.zone = zone_of(r);
    n.alive = tracker_.alive(r);
    n.load = it == node_chunks_.end() ? 0 : it->second;
    n.leaving = leaving_[static_cast<std::size_t>(r)] != 0;
    v.push_back(n);
  }
  return v;
}

bool Coordinator::any_leaving() const {
  for (char c : leaving_)
    if (c) return true;
  return false;
}

const char* Coordinator::state_name(int r) const {
  if (!tracker_.alive(r)) return planned_off_[static_cast<std::size_t>(r)] ? "OFF" : "DEAD";
  return leaving_[static_cast<std::size_t>(r)] ? "LEAVING" : "ALIVE";
}

int Coordinator::live_count(const ChunkInfo& c) const {
  int n = 0;
  for (int r : c.replicas) n += staying(r) ? 1 : 0;
  return n;
}

int Coordinator::up_count(const ChunkInfo& c) const {
  int n = 0;
  for (int r : c.replicas) n += up(r) ? 1 : 0;
  return n;
}

int Coordinator::powered_count(const ChunkInfo& c) const {
  int n = 0;
  for (int r : c.replicas) n += powered(r) ? 1 : 0;
  return n;
}

int Coordinator::count_unprotected() const {
  const int desired = desired_copies(node_views(), replicas_);
  int n = 0;
  for (const auto& kv : chunks_)
    if (live_count(kv.second) < desired) ++n;
  return n;
}

int Coordinator::unrepaired_chunks() const {
  const int desired = desired_copies(node_views(), replicas_);
  int n = 0;
  for (const auto& kv : chunks_)
    if (up_count(kv.second) >= 1 && live_count(kv.second) < desired) ++n;
  return n;
}

// One replica per power zone (least-loaded usable node of each zone). If some zones are
// down, extra nodes are added so the chunk still gets as many copies as possible.
// Only staying nodes receive new copies (a leaving node would lose them from the count);
// if too few nodes stay for the write quorum, every node that is up is used rather than refusing the upload.
std::vector<int> Coordinator::place_chunk(std::vector<uint64_t>& pending) {
  auto load = [&](int r) { return node_chunks_[r] + pending[static_cast<std::size_t>(r)]; };
  std::size_t n_staying = 0;
  for (int r = 1; r < world_size_; ++r) n_staying += staying(r) ? 1 : 0;
  const bool enough = n_staying >= write_quorum();
  auto usable = [&](int r) { return enough ? staying(r) : up(r); };
  std::vector<int> targets;
  for (int z = 0; z < kNumZones; ++z) {
    int best = -1;
    for (int r = 1; r < world_size_; ++r) {
      if (zone_of(r) != z || !usable(r)) continue;
      if (best < 0 || load(r) < load(best)) best = r;
    }
    if (best >= 0) targets.push_back(best);
  }
  // With fewer copies than zones (--replicas 1 or 2, Phase 5) keep the least-loaded zones.
  std::stable_sort(targets.begin(), targets.end(), [&](int a, int b) { return load(a) < load(b); });
  if (targets.size() > static_cast<std::size_t>(replicas_)) targets.resize(static_cast<std::size_t>(replicas_));
  std::sort(targets.begin(), targets.end());
  for (int r : targets) pending[static_cast<std::size_t>(r)]++;
  int n_usable = 0;
  for (int r = 1; r < world_size_; ++r) n_usable += usable(r) ? 1 : 0;
  const std::size_t want = static_cast<std::size_t>(std::min(replicas_, n_usable));
  while (targets.size() < want) {
    int best = -1;
    for (int r = 1; r < world_size_; ++r) {
      if (!usable(r) || std::find(targets.begin(), targets.end(), r) != targets.end()) continue;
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
  cur_poll_gap_ = last_poll_t_ < 0 ? 0.0 : t - last_poll_t_;  // how long the coordinator was not looking
  max_poll_gap_ = std::max(max_poll_gap_, cur_poll_gap_);
  last_poll_t_ = t;

  int drained = 0;  // heartbeats that were already waiting (tells a stall of the coordinator from a frozen machine)
  for (;;) {  // heartbeats
    int flag = 0;
    MPI_Status st;
    MPI_Iprobe(MPI_ANY_SOURCE, kTagHeartbeat, MPI_COMM_WORLD, &flag, &st);
    if (!flag) break;
    recv_message(st.MPI_SOURCE, kTagHeartbeat, &st);
    ++drained;
    // A node whose zone has no power cannot have sent this (it was in flight when the power
    // went): in the real world it would never arrive, so it must not revive the node.
    if (power_off_[static_cast<std::size_t>(st.MPI_SOURCE)]) continue;
    if (tracker_.heartbeat(st.MPI_SOURCE, t)) on_node_alive(st.MPI_SOURCE, t);
  }

  poll_power(t);

  // A long gap since the last look means the coordinator (or the whole machine) was frozen: the nodes were
  // frozen too and could not send a heartbeat. Give them a fresh timeout instead of declaring all of them dead.
  if (cur_poll_gap_ > kStallGapSec) {
    tracker_.forgive(t);
    ++stalls_;
    log_event("coordinator_stall", -1,
              "gap=" + fmt(cur_poll_gap_, 2) + "s heartbeats_waiting=" + std::to_string(drained));
    note("the coordinator did not look for " + fmt(cur_poll_gap_, 1) + " s (" + std::to_string(drained) +
         " heartbeats were waiting); nodes get a fresh timeout");
  }
  for (int r : tracker_.check(t)) on_node_dead(r, t);

  bool acked = false;
  for (;;) {  // repair confirmations
    int flag = 0;
    MPI_Status st;
    MPI_Iprobe(MPI_ANY_SOURCE, kTagReplicaAck, MPI_COMM_WORLD, &flag, &st);
    if (!flag) break;
    auto msg = recv_message(st.MPI_SOURCE, kTagReplicaAck, &st);
    if (msg.size() >= kHeaderSize) handle_replica_ack(msg);
    acked = true;
  }

  for (;;) {  // nodes that came back report the chunks on their disk
    int flag = 0;
    MPI_Status st;
    MPI_Iprobe(MPI_ANY_SOURCE, kTagInventory, MPI_COMM_WORLD, &flag, &st);
    if (!flag) break;
    auto msg = recv_message(st.MPI_SOURCE, kTagInventory, &st);
    read_inventory(st.MPI_SOURCE, msg);
  }
  // Not during an upload or a repair: their newest copies are not in the metadata yet.
  if (busy_ops_ == 0 && repairs_.empty()) delete_unknown_copies();

  // Start the next repair right after one finished (the copy rate matters when a cut is near).
  if (acked || t - last_repair_tick_ >= 0.05) {
    last_repair_tick_ = t;
    repair_tick(t);
  }
  trim_tick(t);
  update_metrics(t);
  serve_bridge();  // dashboard requests (quick ones are answered even during a long upload)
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

// A repair that uses this node as source or target will never finish: cancel it now
// (instead of waiting for the repair timeout) so it is retried with usable nodes.
void Coordinator::cancel_repairs_of(int rank) {
  for (auto it = repairs_.begin(); it != repairs_.end();) {
    if (it->second.source == rank || it->second.target == rank) {
      log_event("repair_cancelled", rank, it->second.hash.substr(0, 8));
      it = repairs_.erase(it);
    } else {
      ++it;
    }
  }
  repair_attempts_.clear();
}

void Coordinator::on_node_dead(int rank, double t) {
  log_event("node_dead", rank,
            "silent=" + fmt(tracker_.age(rank, t), 2) + "s poll_gap=" + fmt(cur_poll_gap_, 2) + "s");
  note("node " + std::to_string(rank) + " (zone " + zone_name(zone_of(rank)) +
       ") is DEAD: no heartbeat for more than " + fmt(kHeartbeatTimeoutMs / 1000.0, 0) + " s");
  cancel_repairs_of(rank);
  last_activity_ = t;
  if (recovery_start_ < 0) recovery_start_ = t;
}

void Coordinator::on_node_alive(int rank, double t) {
  log_event("node_alive", rank, "");
  note("node " + std::to_string(rank) + " (zone " + zone_name(zone_of(rank)) + ") is ALIVE again");
  planned_off_[static_cast<std::size_t>(rank)] = 0;
  repair_attempts_.clear();
  last_activity_ = t;
}

// ================================================================ power simulator and policy

// Two separate things (this is what makes experiment E1 fair):
//  - the WORLD (always runs): executes the schedule on the nodes at the right wall-clock time,
//    by sending the existing crash/restore CONTROL messages to every node of the zone;
//  - the POLICY (only with `precopy on`): reads the schedule too. Nodes of a zone about to
//    lose power become LEAVING (the repair engine copies their chunks to staying nodes), and at
//    the cut they are marked OFF at once. With `precopy off` the coordinator is blind: it only
//    finds out through missing heartbeats, exactly as in Phase 2.
void Coordinator::poll_power(double t) {
  const double w = wall_now();

  // 1. policy: which nodes are leaving?
  bool changed = false;
  for (int r = 1; r < world_size_; ++r) {
    const std::size_t i = static_cast<std::size_t>(r);
    const bool want = precopy_ && !power_off_[i] &&
                      schedule_.zone_state(zone_of(r), w, lead_) == ZoneState::kLeaving;
    if (want == (leaving_[i] != 0)) continue;
    leaving_[i] = want ? 1 : 0;
    changed = true;
    last_activity_ = t;
    if (want) {
      log_event("node_leaving", r, "lead=" + fmt(lead_, 1));
      note("node " + std::to_string(r) + " (zone " + zone_name(zone_of(r)) +
           ") is LEAVING: its zone loses power soon, copying its chunks to nodes that stay on");
    }
  }
  if (changed) {
    if (any_leaving() && protected_logged_) {
      protected_logged_ = false;
      if (lead_started_ < 0) lead_started_ = t;
    }
    repair_attempts_.clear();
  }

  // 2. world: zones that lose or regain power right now
  std::vector<char> going_off(static_cast<std::size_t>(world_size_), 0);
  bool any_off = false;
  for (int r = 1; r < world_size_; ++r) {
    const std::size_t i = static_cast<std::size_t>(r);
    const bool off = !schedule_.powered(zone_of(r), w);
    if (off && !power_off_[i]) {
      going_off[i] = 1;
      any_off = true;
    } else if (!off && power_off_[i]) {
      power_on_node(r, t);
    }
  }
  if (any_off) {
    // How well are the chunks protected? Count with the dying zones as leaving (even if the lead
    // time was 0, or pre-copy is off, and they never were).
    std::vector<char> saved = leaving_;
    for (int r = 1; r < world_size_; ++r)
      if (going_off[static_cast<std::size_t>(r)]) leaving_[static_cast<std::size_t>(r)] = 1;
    const int unprotected = count_unprotected();
    leaving_ = saved;
    last_cut_unprotected_ = unprotected;
    if (precopy_) {
      unprotected_at_cut_ = unprotected;
      if (unprotected > 0) {
        log_event("unprotected_at_cut", -1, "chunks=" + std::to_string(unprotected));
        note("WARNING: the power is cut but " + std::to_string(unprotected) +
             " chunk(s) do not yet have their copies on nodes that stay on (lead time too short?)");
      }
    }
    for (int r = 1; r < world_size_; ++r)
      if (going_off[static_cast<std::size_t>(r)]) power_off_node(r, t);
  }
}

void Coordinator::power_off_node(int rank, double t) {
  const std::size_t i = static_cast<std::size_t>(rank);
  MsgHeader h = make_header(std::string(kHashLen, '0'), 0, 0, kCtlCrash);
  MPI_Send(&h, static_cast<int>(kHeaderSize), MPI_BYTE, rank, kTagControl, MPI_COMM_WORLD);
  power_off_[i] = 1;
  leaving_[i] = 0;
  last_power_off_t_ = t;
  last_activity_ = t;
  log_event("power_off", rank, std::string("zone=") + zone_name(zone_of(rank)) +
                                   " unprotected=" + std::to_string(last_cut_unprotected_));
  if (precopy_) {
    planned_off_[i] = 1;
    tracker_.set_dead(rank);  // known at once: no 3 s wait and no node_dead event
    cancel_repairs_of(rank);
    note("node " + std::to_string(rank) + " (zone " + zone_name(zone_of(rank)) +
         ") is OFF: power cut (planned)");
  } else {
    note("POWER CUT: node " + std::to_string(rank) + " (zone " + zone_name(zone_of(rank)) +
         ") lost power (the coordinator has not noticed yet)");
  }
}

void Coordinator::power_on_node(int rank, double t) {
  const std::size_t i = static_cast<std::size_t>(rank);
  power_off_[i] = 0;
  last_power_on_t_ = t;
  last_activity_ = t;
  if (!simulated_crash_[i]) {  // a node that was also crashed by hand stays crashed
    MsgHeader h = make_header(std::string(kHashLen, '0'), 0, 0, kCtlRestore);
    MPI_Send(&h, static_cast<int>(kHeaderSize), MPI_BYTE, rank, kTagControl, MPI_COMM_WORLD);
  }
  log_event("power_on", rank, std::string("zone=") + zone_name(zone_of(rank)));
  note("power is back for node " + std::to_string(rank) + " (zone " + zone_name(zone_of(rank)) + ")");
}

// ================================================================ trimming extra copies

// After a quiet period (no node change, no repair, no cut in its lead window) a chunk with more
// staying copies than desired loses the surplus: metadata first, then a DELETE to the node.
void Coordinator::trim_tick(double t) {
  if (t - last_trim_check_ < 0.25) return;
  last_trim_check_ = t;
  if (!repairs_.empty() || any_leaving() || busy_ops_ > 0) {
    last_activity_ = t;
    return;
  }
  if (t - last_activity_ < kTrimGraceSec) return;

  std::vector<NodeView> view = node_views();
  const int desired = desired_copies(view, replicas_);
  int trimmed = 0;
  for (auto& kv : chunks_) {
    ChunkInfo& ci = kv.second;
    for (;;) {
      const int victim = choose_trim_victim(ci.replicas, view, desired);
      if (victim < 0) break;
      ci.replicas.erase(std::remove(ci.replicas.begin(), ci.replicas.end(), victim),
                        ci.replicas.end());
      if (node_chunks_[victim] > 0) node_chunks_[victim]--;
      for (auto& n : view)
        if (n.rank == victim && n.load > 0) n.load--;
      meta_dirty_ = true;
      send_delete(kv.first, victim);
      log_event("trim", victim, kv.first.substr(0, 8));
      ++trimmed;
    }
  }
  if (trimmed > 0) {
    trimmed_total_ += trimmed;
    save_metadata();
    log_event("trim_done", -1, "copies=" + std::to_string(trimmed));
    note("trimmed " + std::to_string(trimmed) + " surplus chunk copy/copies (back to " +
         std::to_string(desired) + " per chunk)");
  }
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
    if (any_leaving()) {  // a copy made during a lead window: the cost of pre-emptive replication
      ++precopy_copies_;
      precopy_bytes_ += chunks_[r.hash].size;
    }
    log_event("repair_done", r.target,
              r.hash.substr(0, 8) + " from=" + std::to_string(r.source) + " seconds=" +
                  fmt(now() - r.started, 3));
  } else {
    fail_repair(r, h.status == kNotFound ? "source has no copy" : "target rejected the copy");
    // The source's copy is missing or damaged: do not copy from it again.
    if (h.status == kNotFound || h.status == kHashMismatch) drop_bad_copy(r.hash, r.source);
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
  const int desired = desired_copies(view, replicas_);

  std::map<std::string, std::vector<int>> inflight;
  for (const auto& kv : repairs_) inflight[kv.second.hash].push_back(kv.second.target);

  std::vector<RepairNeed> needs;
  int unrepaired = 0;
  for (const auto& kv : chunks_) {
    const int live = live_copies(kv.second.replicas, view);  // staying copies: the ones that count
    // Fine, or nothing left to copy from. A chunk whose copies are all on leaving nodes has
    // live = 0 but can still be read, so it is copied first.
    if (live >= desired || up_copies(kv.second.replicas, view) < 1) continue;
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
  if (!repairs_.empty()) last_activity_ = t;  // trimming waits for a quiet cluster
  if (any_leaving() && !protected_logged_ && repairs_.empty() && unrepaired == 0) {
    protected_logged_ = true;
    last_protected_seconds_ = t - lead_started_;
    log_event("protected", -1, "seconds=" + fmt(last_protected_seconds_, 3));
    note("protected: every chunk has " + std::to_string(desired) +
         " copies on nodes that stay on (" + fmt(last_protected_seconds_, 1) +
         " s after the lead window started)");
  }
  if (!any_leaving()) lead_started_ = -1;
  if (meta_dirty_ && repairs_.empty()) save_metadata();
}

void Coordinator::update_metrics(double t) {
  if (t - last_metric_t_ < 0.1) return;
  const double dt = t - last_metric_t_;
  last_metric_t_ = t;
  under_full_seconds_ += dt * cnt_under_full_;
  at_risk_seconds_ += dt * cnt_at_risk_;
  unavail_seconds_ += dt * cnt_unavail_;
  cnt_under_full_ = cnt_at_risk_ = cnt_unavail_ = 0;
  // Measured against the PHYSICAL state of the nodes (the simulator's truth), not against what
  // the failure detector believes: otherwise the 3 s a blind coordinator spends not knowing
  // would be hidden, and experiment E1 could not compare the two policies fairly.
  for (const auto& kv : chunks_) {
    const int p = powered_count(kv.second);
    if (p < replicas_) ++cnt_under_full_;
    if (p < 2) ++cnt_at_risk_;
    if (p < 1) ++cnt_unavail_;
  }
}

void Coordinator::finish_repairs(double timeout_s) {
  if (!repairs_.empty()) wait_until([&] { return repairs_.empty(); }, timeout_s);
}

void Coordinator::drain_stray_messages() {
  const double end = now() + 0.1;
  const int tags[] = {kTagHeartbeat, kTagReplicaAck, kTagPutAck, kTagChunkData, kTagInventory};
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

bool Coordinator::put_file(const std::string& path, const std::string& name, PutStats* stats) {
  BusyGuard busy(busy_ops_);
  std::ifstream in(path, std::ios::binary | std::ios::ate);
  if (!in) {
    errorf("error: cannot open '%s'\n", path.c_str());
    return false;
  }
  const uint64_t size = static_cast<uint64_t>(in.tellg());
  in.seekg(0);

  FileMeta fm;
  fm.size = size;
  std::vector<std::string> old_chunks;  // of the version that this upload replaces
  if (auto it = files_.find(name); it != files_.end()) {
    fm.version = it->second.version + 1;
    old_chunks = it->second.chunks;
  }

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
  // Every copy sent to a node before the commit. If the upload fails they are stray files nobody knows
  // about, so the guard deletes them again (Phase 5b).
  std::vector<std::pair<std::string, int>> strays;
  struct StrayGuard {
    Coordinator* self;
    std::vector<std::pair<std::string, int>>* list;
    bool committed;
    ~StrayGuard() {
      if (!committed && !list->empty()) self->discard_strays(*list);
    }
  } stray_guard{this, &strays, false};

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
        errorf("error: read failed on '%s'\n", path.c_str());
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
    const std::size_t need = write_quorum();
    const uint32_t base = next_seq_;
    next_seq_ += static_cast<uint32_t>(n);
    std::vector<uint64_t> pending(static_cast<std::size_t>(world_size_), 0);
    std::vector<std::vector<int>> targets(n);
    for (int i = 0; i < n; ++i) {
      targets[i] = place_chunk(pending);
      if (targets[i].size() < need) {
        errorf("error: only %zu storage node(s) alive, an upload needs %zu; upload aborted\n",
               targets[i].size(), need);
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
        strays.emplace_back(hashes[i], r);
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
      if (acked[i].size() < need) {
        errorf("error: chunk %zu got %zu acks, needs %zu; upload aborted\n", first + i,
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
  stray_guard.committed = true;  // the copies are known now
  const double elapsed = MPI_Wtime() - t_start;
  const std::size_t nchunks = fm.chunks.size();
  files_[name] = std::move(fm);
  release_chunks(old_chunks);  // also writes the metadata
  log_event("file_stored", -1, "name=" + name + " chunks=" + std::to_string(nchunks));
  std::printf("stored '%s': %.2f MB, %zu chunks, version %d, %.2f s (%.1f MB/s), hashing %.3f s "
              "on %d OpenMP threads",
              name.c_str(), mb(double(size)), nchunks, files_[name].version, elapsed,
              elapsed > 0 ? mb(double(size)) / elapsed : 0.0, hash_time, omp_get_max_threads());
  if (timeouts > 0) std::printf(", %d copy/copies did not answer in time", timeouts);
  std::printf("\n");
  if (stats) *stats = PutStats{elapsed, hash_time, timeouts, nchunks};
  return true;
}

// ================================================================ GET

// Asks one node for one chunk (used for fallbacks). Returns true only for a verified copy.
bool Coordinator::fetch_chunk(int rank, const std::string& hash, uint32_t size,
                              std::vector<uint8_t>& out, bool& bad) {
  bad = false;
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
    out.assign(msg.begin() + kHeaderSize, msg.end());
    bad = h.status != kOk || out.size() != size || sha256_hex(out.data(), out.size()) != hash;
    return !bad;
  }
}

bool Coordinator::get_file(const std::string& name, const std::string& out_path,
                           GetStats& stats) {
  auto it = files_.find(name);
  if (it == files_.end()) {
    errorf("error: no such file '%s'\n", name.c_str());
    return false;
  }
  BusyGuard busy(busy_ops_);
  const FileMeta& fm = it->second;
  std::ofstream out(out_path, std::ios::binary | std::ios::trunc);
  if (!out) {
    errorf("error: cannot write '%s'\n", out_path.c_str());
    return false;
  }

  const double t_start = MPI_Wtime();
  const std::size_t total = fm.chunks.size();
  // Each download starts where the previous one stopped, so two downloads in a row look at all 3 copies.
  const std::size_t round = reads_done_++ * kReadQuorum;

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
      // Replicas that can answer now. Reads prefer nodes that stay on; a leaving node (its zone
      // loses power soon) is used only after them. The start rotates to spread the load.
      std::vector<int> stay, leave;
      for (int r : infos[i]->replicas) {
        if (staying(r)) stay.push_back(r);
        else if (up(r)) leave.push_back(r);
      }
      if (!stay.empty()) std::rotate(stay.begin(), stay.begin() + static_cast<std::ptrdiff_t>((first + i + round) % stay.size()), stay.end());
      live[i] = stay;
      live[i].insert(live[i].end(), leave.begin(), leave.end());
      if (live[i].empty()) {
        errorf("error: chunk %zu of '%s' is unavailable (every node holding it is down)\n",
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
        int r = live[i][k];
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
    std::vector<std::pair<int, int>> bad_copies;  // (position in the batch, rank)
    for (const Reply& rp : replies)
      if (!rp.valid) bad_copies.emplace_back(static_cast<int>(rp.idx), rp.src);
    for (int i = 0; i < n; ++i) {
      if (chosen[i]) continue;
      bool ok = false;
      for (int r : live[i]) {
        if (std::find(asked[i].begin(), asked[i].end(), r) != asked[i].end()) continue;
        bool bad = false;
        if (fetch_chunk(r, fm.chunks[first + i], infos[i]->size, fallback_data[i], bad)) {
          ok = true;
          ++stats.fallbacks;
          break;
        }
        ++stats.bad_replicas;
        if (bad) bad_copies.emplace_back(i, r);
      }
      if (!ok) {
        errorf("error: chunk %zu of '%s' is unrecoverable (no valid live replica)\n",
                    first + i, name.c_str());
        return false;
      }
    }

    // A good copy of every chunk was found: have the damaged ones made again.
    for (const auto& [i, r] : bad_copies) drop_bad_copy(fm.chunks[first + i], r);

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
  std::printf("%-6s %-5s %-8s %-16s %8s\n", "rank", "zone", "state", "last heartbeat", "chunks");
  for (int r = 1; r < world_size_; ++r) {
    char age[32];
    std::snprintf(age, sizeof(age), "%.1f s ago", tracker_.age(r, t));
    const std::size_t i = static_cast<std::size_t>(r);
    const char* note_text = simulated_crash_[i] ? "   (crash simulated)"
                            : power_off_[i]     ? "   (power cut)"
                                                : "";
    std::printf("%-6d %-5c %-8s %-16s %8llu%s\n", r, zone_name(zone_of(r)), state_name(r), age,
                (unsigned long long)node_chunks_[r], note_text);
  }
}

void Coordinator::print_health() {
  poll_events();
  int up_nodes = 0, staying_n = 0;
  for (int r = 1; r < world_size_; ++r) {
    up_nodes += up(r) ? 1 : 0;
    staying_n += staying(r) ? 1 : 0;
  }
  int full = 0, two = 0, one = 0, zero = 0;
  for (const auto& kv : chunks_) {
    const int live = live_count(kv.second);
    if (live >= replicas_) ++full;
    else if (live == 2) ++two;
    else if (live == 1) ++one;
    else ++zero;
  }
  const int waiting = unrepaired_chunks();
  std::printf("nodes up: %d of %d (%d will stay on)    unique chunks: %zu\n", up_nodes,
              world_size_ - 1, staying_n, chunks_.size());
  std::printf("copies that will stay on (nodes alive and not leaving):\n");
  std::printf("  chunks with %d+ copies : %d\n", replicas_, full);
  std::printf("  chunks with 2 copies  : %d\n", two);
  std::printf("  chunks with 1 copy    : %d   (at risk)\n", one);
  std::printf("  chunks with 0 copies  : %d   (every holder is leaving, down or off)\n", zero);
  std::printf("repairs: %zu in flight, %d chunk(s) still below target, %d done, %d failed\n",
              repairs_.size(), waiting, repairs_done_, repairs_failed_);
  const double w = wall_now();
  int upcoming = 0;
  for (const auto& c : schedule_.list()) upcoming += c.end() > w ? 1 : 0;
  std::printf("power: pre-copy %s, lead time %.0f s, %d cut(s) scheduled or running\n",
              precopy_ ? "ON" : "OFF", lead_, upcoming);
  if (!precopy_) {
    std::printf("protection: pre-copy is off (the schedule is ignored; repair starts after the cut)\n");
  } else if (any_leaving()) {
    if (protected_logged_) std::printf("protection: PROTECTED (%.1f s after the lead window started)\n", last_protected_seconds_);
    else std::printf("protection: copying, %d chunk(s) still to protect\n", count_unprotected());
  } else if (unprotected_at_cut_ >= 0) {
    std::printf("protection: last cut started with %d chunk(s) unprotected\n", unprotected_at_cut_);
  } else {
    std::printf("protection: no cut in its lead window\n");
  }
  std::printf("pre-copied: %llu copies, %.1f MB    trimmed afterwards: %d surplus copies\n",
              (unsigned long long)precopy_copies_, mb(double(precopy_bytes_)), trimmed_total_);
  std::printf("chunk-seconds (physical state of the nodes): below %d powered copies %.1f, below 2: "
              "%.1f, with none: %.1f\n",
              replicas_, under_full_seconds_, at_risk_seconds_, unavail_seconds_);
  if (last_recovery_seconds_ >= 0)
    std::printf("last full recovery: %.1f s after the failure\n", last_recovery_seconds_);
  else
    std::printf("last full recovery: -\n");
}

// ================================================================ file delete (Phase 4)

// Phase 5b: an upload that fails (write quorum lost, node died) must not leave chunk files behind that the
// metadata never heard of. Messages to one node arrive in order, so a DELETE is handled after the PUT it undoes.
// A copy the metadata does know (the same chunk in another file) is kept. Nodes that are down are cleaned when
// they come back (see delete_unknown_copies).
void Coordinator::discard_strays(const std::vector<std::pair<std::string, int>>& strays) {
  std::set<std::pair<std::string, int>> seen;
  int sent = 0;
  for (const auto& [hash, rank] : strays) {
    if (!seen.insert({hash, rank}).second) continue;
    auto ci = chunks_.find(hash);
    if (ci != chunks_.end() &&
        std::find(ci->second.replicas.begin(), ci->second.replicas.end(), rank) != ci->second.replicas.end())
      continue;
    send_delete(hash, rank);
    ++sent;
  }
  log_event("upload_discarded", -1, "copies_removed=" + std::to_string(sent));
}

// Removes a file and the chunks that no other file uses.
bool Coordinator::delete_file(const std::string& name, int& chunks_freed) {
  chunks_freed = 0;
  auto it = files_.find(name);
  if (it == files_.end()) {
    errorf("error: no such file '%s'\n", name.c_str());
    return false;
  }
  const std::vector<std::string> hashes = it->second.chunks;
  files_.erase(it);
  chunks_freed = release_chunks(hashes);
  log_event("file_deleted", -1, "name=" + name + " chunks_freed=" + std::to_string(chunks_freed));
  std::printf("deleted '%s': %d chunk(s) freed\n", name.c_str(), chunks_freed);
  return true;
}

// ================================================================ bridge (Phase 4)

namespace {

std::string lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

json err_reply(const json& id, const std::string& msg, const char* code = "bad_request") {
  return {{"id", id}, {"ok", false}, {"error", msg}, {"code", code}};
}

json ok_reply(const json& id, json body = json::object()) {
  body["id"] = id;
  body["ok"] = true;
  return body;
}

}  // namespace

bool Coordinator::is_heavy_op(const std::string& op) {
  return op == "put" || op == "get" || op == "delete" || op == "shutdown";
}

json Coordinator::nodes_json() {
  const double t = now();
  std::map<int, uint64_t> bytes;
  for (const auto& kv : chunks_)
    for (int r : kv.second.replicas) bytes[r] += kv.second.size;
  json a = json::array();
  for (int r = 1; r < world_size_; ++r) {
    const std::size_t i = static_cast<std::size_t>(r);
    auto cit = node_chunks_.find(r);
    a.push_back({{"rank", r},
                 {"zone", std::string(1, zone_name(zone_of(r)))},
                 {"state", lower(state_name(r))},
                 {"heartbeat_age", tracker_.age(r, t)},
                 {"chunks", cit == node_chunks_.end() ? 0 : cit->second},
                 {"mb", mb(double(bytes[r]))},
                 {"crashed", simulated_crash_[i] != 0},
                 {"power_off", power_off_[i] != 0}});
  }
  return a;
}

json Coordinator::cuts_json() const {
  const double w = wall_now();
  json a = json::array();
  for (const auto& c : schedule_.list()) {
    const char* status = w < c.start - lead_ ? "scheduled"
                         : w < c.start       ? "lead"
                         : w < c.end()       ? "off"
                                             : "done";
    a.push_back({{"id", c.id},
                 {"zone", std::string(1, zone_name(c.zone))},
                 {"start", c.start},
                 {"duration", c.duration},
                 {"status", status},
                 {"lead_starts_in", c.start - lead_ - w},
                 {"starts_in", c.start - w},
                 {"ends_in", c.end() - w}});
  }
  return a;
}

json Coordinator::zones_json() const {
  const double w = wall_now();
  json a = json::array();
  for (int z = 0; z < kNumZones; ++z) {
    const PowerCut* next = nullptr;  // the running cut, else the earliest one still ahead
    for (const auto& c : schedule_.list()) {
      if (c.zone != z || c.end() <= w) continue;
      if (!next || c.start < next->start) next = &c;
    }
    json cut = nullptr;
    if (next)
      cut = {{"id", next->id}, {"starts_in", next->start - w}, {"ends_in", next->end() - w}};
    a.push_back({{"zone", std::string(1, zone_name(z))},
                 {"powered", schedule_.powered(z, w)},
                 {"lead_window", schedule_.zone_state(z, w, lead_) == ZoneState::kLeaving},
                 {"cut", cut}});
  }
  return a;
}

json Coordinator::health_json() const {
  int nodes_up = 0, nodes_staying = 0;
  for (int r = 1; r < world_size_; ++r) {
    nodes_up += up(r) ? 1 : 0;
    nodes_staying += staying(r) ? 1 : 0;
  }
  int full = 0, two = 0, one = 0, zero = 0;
  for (const auto& kv : chunks_) {
    const int live = live_count(kv.second);
    if (live >= replicas_) ++full;
    else if (live == 2) ++two;
    else if (live == 1) ++one;
    else ++zero;
  }
  const char* pstate = !precopy_                ? "off"
                       : !any_leaving()         ? (unprotected_at_cut_ >= 0 ? "last_cut" : "idle")
                       : protected_logged_      ? "protected"
                                                : "copying";
  json prot = {{"state", pstate},
               {"seconds", last_protected_seconds_ >= 0 ? json(last_protected_seconds_) : json(nullptr)},
               {"unprotected", any_leaving() ? count_unprotected() : std::max(0, unprotected_at_cut_)}};
  return {{"nodes_up", nodes_up},
          {"nodes_staying", nodes_staying},
          {"desired_copies", desired_copies(node_views(), replicas_)},
          {"histogram", {{"full", full}, {"two", two}, {"one", one}, {"zero", zero}}},
          {"repairs", {{"in_flight", repairs_.size()}, {"done", repairs_done_}, {"failed", repairs_failed_}}},
          {"below_target", unrepaired_chunks()},
          {"protection", prot},
          {"precopied", {{"copies", precopy_copies_}, {"mb", mb(double(precopy_bytes_))}}},
          {"last_cut_unprotected", last_cut_unprotected_},
          {"trimmed", trimmed_total_},
          {"chunk_seconds",
           {{"below_full", under_full_seconds_}, {"at_risk", at_risk_seconds_}, {"unavailable", unavail_seconds_}}},
          {"last_recovery", last_recovery_seconds_ >= 0 ? json(last_recovery_seconds_) : json(nullptr)}};
}

// Chunk ids are shortened to 8 characters, as in the events.
json Coordinator::files_json() const {
  json a = json::array();
  for (const auto& [name, fm] : files_) {
    json ids = json::array();
    for (const std::string& h : fm.chunks) ids.push_back(h.substr(0, 8));
    a.push_back({{"name", name}, {"size", fm.size}, {"chunks", fm.chunks.size()}, {"version", fm.version},
                 {"chunk_ids", ids}});
  }
  return a;
}

json Coordinator::chunk_map_json() const {
  json a = json::array();
  for (const auto& [hash, ci] : chunks_)
    a.push_back({{"id", hash.substr(0, 8)}, {"size", ci.size}, {"nodes", ci.replicas}});
  return a;
}

json Coordinator::events_json(uint64_t since) const {
  json a = json::array();
  for (const auto& e : event_ring_)
    if (e.id > since)
      a.push_back({{"id", e.id}, {"time", e.t}, {"event", e.event}, {"node", e.node}, {"detail", e.detail}});
  return a;
}

json Coordinator::snapshot_json() {
  return {{"time", now()},
          {"wall", wall_now()},
          {"precopy", precopy_},
          {"lead", lead_},
          {"nodes", nodes_json()},
          {"zones", zones_json()},
          {"cuts", cuts_json()},
          {"health", health_json()},
          {"counts", {{"files", files_.size()}, {"chunks", chunks_.size()}}},
          {"last_event_id", next_event_id_ - 1}};
}

// Takes every request the bridge has received. Quick ones are answered at once; heavy ones
// (put/get/delete/shutdown) wait in heavy_q_ for the main loop. Because poll_events calls this, the
// dashboard keeps getting answers while a long upload is running.
void Coordinator::serve_bridge() {
  if (!bridge_ || serving_) return;
  serving_ = true;
  Bridge::Request r;
  while (bridge_->poll(r)) {
    const std::string op = r.msg.contains("op") && r.msg["op"].is_string() ? r.msg["op"].get<std::string>() : "";
    if (is_heavy_op(op)) heavy_q_.push_back(std::move(r));
    else bridge_->reply(r.conn, handle_request(r.msg));
  }
  serving_ = false;
}

json Coordinator::handle_request(const json& req) {
  const json id = req.contains("id") ? req["id"] : json(nullptr);
  try {
    const std::string op = req.at("op").get<std::string>();
    auto zone_arg = [&](int& z) {
      z = parse_zone(req.at("zone").get<std::string>());
      return z >= 0;
    };
    auto rank_arg = [&](int& rk) {
      rk = req.at("rank").get<int>();
      return rk >= 1 && rk < world_size_;
    };

    if (op == "snapshot") return ok_reply(id, snapshot_json());
    if (op == "files") return ok_reply(id, {{"files", files_json()}, {"chunk_map", chunk_map_json()}});
    if (op == "events")
      return ok_reply(id, {{"events", events_json(req.value("since", uint64_t(0)))}});

    if (op == "put") {
      const std::string path = req.at("path").get<std::string>();
      const std::string name = req.contains("name") ? req["name"].get<std::string>()
                                                    : fs::path(path).filename().string();
      last_error_.clear();
      const double t0 = now();
      if (!put_file(path, name)) return err_reply(id, last_error_.empty() ? "upload failed" : last_error_);
      const double secs = now() - t0;
      const FileMeta& fm = files_[name];
      return ok_reply(id, {{"name", name}, {"size", fm.size}, {"chunks", fm.chunks.size()},
                           {"version", fm.version}, {"seconds", secs},
                           {"mb_per_s", secs > 0 ? mb(double(fm.size)) / secs : 0.0}});
    }
    if (op == "get") {
      const std::string name = req.at("name").get<std::string>();
      const std::string out = req.at("out").get<std::string>();
      last_error_.clear();
      GetStats st;
      if (!get_file(name, out, st))
        return err_reply(id, last_error_.empty() ? "download failed" : last_error_,
                         files_.count(name) ? "bad_request" : "not_found");
      log_event("file_downloaded", -1, "name=" + name);
      return ok_reply(id, {{"size", files_[name].size}, {"seconds", st.seconds},
                           {"bad_replicas", st.bad_replicas}, {"timeouts", st.timeouts},
                           {"degraded", st.degraded}});
    }
    if (op == "delete") {
      const std::string name = req.at("name").get<std::string>();
      int freed = 0;
      last_error_.clear();
      if (!delete_file(name, freed)) return err_reply(id, last_error_, "not_found");
      return ok_reply(id, {{"chunks_freed", freed}});
    }
    if (op == "crash" || op == "restore") {
      int rk = 0;
      if (!rank_arg(rk)) return err_reply(id, "rank must be between 1 and " + std::to_string(world_size_ - 1));
      if (op == "crash") crash_node(rk); else restore_node(rk);
      return ok_reply(id);
    }
    if (op == "cut_add") {
      int z = 0;
      if (!zone_arg(z)) return err_reply(id, "zone must be A, B or C");
      const double duration = req.at("duration_s").get<double>();
      if (!(duration > 0)) return err_reply(id, "duration_s must be a positive number of seconds");
      const double w = wall_now();
      double start = 0;
      if (req.contains("in_s")) {
        const double delay = req["in_s"].get<double>();
        if (!(delay >= 0)) return err_reply(id, "in_s must be 0 or more");
        start = w + delay;
      } else if (req.contains("at")) {
        if (!parse_clock(req["at"].get<std::string>(), w, start)) return err_reply(id, "'at' needs a time like 18:30");
      } else {
        return err_reply(id, "give in_s (seconds from now) or at (HH:MM)");
      }
      const int cid = add_cut(z, start, duration);
      note("cut #" + std::to_string(cid) + ": zone " + zone_name(z) + " loses power in " + fmt(start - w, 0) +
           " s for " + fmt(duration, 0) + " s (dashboard)");
      json body = {{"cut_id", cid}};
      if (schedule_.has_total_blackout(kNumZones))
        body["warning"] = "at some moment this schedule leaves no zone powered; one zone must stay on";
      return ok_reply(id, body);
    }
    if (op == "cut_remove") {
      const int cid = req.at("cut_id").get<int>();
      if (!schedule_.remove(cid)) return err_reply(id, "no cut with id " + std::to_string(cid), "not_found");
      save_schedule();
      log_event("cut_removed", -1, "id=" + std::to_string(cid));
      return ok_reply(id);
    }
    if (op == "power") {
      int z = 0;
      if (!zone_arg(z)) return err_reply(id, "zone must be A, B or C");
      const double w = wall_now();
      json body = json::object();
      if (!req.at("on").get<bool>()) {
        const int cid = add_cut(z, w, 10.0 * 365 * 24 * 3600);  // until power is switched on again
        body["cut_id"] = cid;
        note(std::string("zone ") + zone_name(z) + " has no power now (dashboard)");
        if (schedule_.has_total_blackout(kNumZones))
          body["warning"] = "no zone is powered any more; one zone must stay on";
      } else {
        const int n = schedule_.stop(z, w);
        save_schedule();
        body["ended"] = n;
        note(std::string("power returns to zone ") + zone_name(z) + " (dashboard)");
      }
      return ok_reply(id, body);
    }
    if (op == "precopy") {
      precopy_ = req.at("on").get<bool>();
      if (!precopy_) std::fill(leaving_.begin(), leaving_.end(), 0);
      log_event(precopy_ ? "precopy_on" : "precopy_off", -1, "");
      return ok_reply(id, {{"precopy", precopy_}});
    }
    if (op == "lead") {
      const double v = req.at("seconds").get<double>();
      if (!(v >= 0)) return err_reply(id, "seconds must be 0 or more");
      lead_ = v;
      return ok_reply(id, {{"lead", lead_}});
    }
    if (op == "shutdown") {
      quit_requested_ = true;
      return ok_reply(id);
    }
    return err_reply(id, "unknown op '" + op + "'");
  } catch (const json::exception& e) {
    return err_reply(id, std::string("bad request: ") + e.what());
  }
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

  report(put_file(src, "selftest.bin"), "upload (write quorum W = " + std::to_string(std::min(kWriteQuorum, replicas_)) + ")");
  const FileMeta& fm = files_["selftest.bin"];

  if (world_size_ == kNumStorageNodes + 1) {
    bool three = true, zones_ok = true;
    for (const auto& h : fm.chunks) {
      const ChunkInfo& c = chunks_[h];
      three = three && c.replicas.size() >= std::size_t(replicas_);
      std::set<int> z;
      for (int r : c.replicas) z.insert(zone_of(r));
      zones_ok = zones_ok && z.size() == std::size_t(replicas_);
    }
    report(three, "every chunk has at least " + std::to_string(replicas_) + (replicas_ == 1 ? " replica" : " replicas"));
    report(zones_ok, replicas_ == 1 ? std::string("one copy per chunk")
                                    : "the replicas are in " + std::to_string(replicas_) + " different zones");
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
    // The second download reads replicas[2] and replicas[0] of chunk 0, so damage the latter.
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

  // Delete (Phase 4): a chunk that another file also uses survives, the others disappear from disk.
  {
    const std::string src2 = (tmp / "selftest_b.bin").string();
    write_random_file(src2, 2 * std::size_t(kChunkSize), 42);  // same bytes as the first 2 chunks
    report(put_file(src2, "selftest_b.bin"), "upload a second file that shares chunks with the first");
    const std::set<std::string> first_chunks(files_["selftest.bin"].chunks.begin(),
                                             files_["selftest.bin"].chunks.end());
    const std::set<std::string> second_chunks(files_["selftest_b.bin"].chunks.begin(),
                                              files_["selftest_b.bin"].chunks.end());
    int exclusive = 0;
    std::vector<std::pair<int, std::string>> on_disk;  // where the chunks to be freed are stored
    for (const auto& h : first_chunks) {
      if (second_chunks.count(h)) continue;
      ++exclusive;
      for (int r : chunks_[h].replicas) on_disk.emplace_back(r, h);
    }
    const std::size_t chunks_before = chunks_.size();
    int freed = 0;
    report(delete_file("selftest.bin", freed) && freed == exclusive,
           "rm frees only the chunks that no other file uses");
    report(!files_.count("selftest.bin") && chunks_.size() == chunks_before - std::size_t(exclusive),
           "the metadata forgets the file and its chunks");
    auto gone = [&] {
      for (const auto& [r, h] : on_disk)
        if (fs::exists(fs::path(data_dir_) / ("node_" + std::to_string(r)) / (h + ".chunk"))) return false;
      return true;
    };
    report(wait_until(gone, 3.0), "the freed chunk files disappear from the nodes' disks");
    std::remove(dst.c_str());
    GetStats s3;
    ok = get_file("selftest_b.bin", dst, s3);
    report(ok && files_equal(src2, dst), "the file that shared chunks still downloads byte-identical");
    report(delete_file("selftest_b.bin", freed) && freed == int(second_chunks.size()),
           "deleting the second file frees its remaining chunks");
    report(chunks_.size() == chunks_before - std::size_t(exclusive) - second_chunks.size(),
           "no chunk of the test is left in the metadata");
    int none = 0;
    report(!delete_file("selftest.bin", none), "deleting an unknown file is refused");
    std::remove(src2.c_str());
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
      if (!up(r)) return false;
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
      if (up(r)) alive_zones.insert(zone_of(r));
    for (const auto& h : files_[name].chunks) {
      const ChunkInfo& ci = chunks_[h];
      if (live_count(ci) < want) return false;
      if (zones) {
        std::set<int> z;
        for (int r : ci.replicas)
          if (up(r)) z.insert(zone_of(r));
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
            if (up(r)) return false;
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

  // ---- 5. the whole machine freezes for a few seconds (Phase 5b, found by experiment E3)
  std::printf("-- 5. the machine stalls for 5 s (every process is frozen): nobody may be declared dead\n");
  {
    const double t = now();
    const int dead_before = static_cast<int>(
        std::count_if(event_ring_.begin(), event_ring_.end(), [](const EventRec& e) { return e.event == "node_dead"; }));
    // What the coordinator sees after a freeze: its previous look was 5 s ago and every node's last
    // heartbeat is 5 s old (nobody could send one while frozen).
    for (int r = 1; r < world_size_; ++r) tracker_.heartbeat(r, t - 5.0);
    last_poll_t_ = t - 5.0;
    poll_events();
    const int dead_after = static_cast<int>(
        std::count_if(event_ring_.begin(), event_ring_.end(), [](const EventRec& e) { return e.event == "node_dead"; }));
    report(dead_after == dead_before && all_alive(every_node),
           "no node was declared dead because of the stall (" + std::to_string(dead_after - dead_before) +
               " false deaths)");
    const bool logged = std::any_of(event_ring_.begin(), event_ring_.end(),
                                    [](const EventRec& e) { return e.event == "coordinator_stall"; });
    report(logged, "the stall was logged as coordinator_stall");
    // A real crash right after is still found (the guard only forgives the silence before the stall).
    const double d2 = crash_and_detect({2});
    report(d2 >= 1.5 && d2 <= 4.5, "a real crash after the stall is still detected (" + fmt(d2, 1) + " s)");
    report(restore_and_wait({2}), "node 2 restored");
  }

  // ---- 6. a failed upload leaves nothing behind (Phase 5b, found by experiment E3)
  std::printf("-- 6. an upload fails halfway (zones B and C die): no stray chunk files may stay on the live nodes\n");
  {
    const std::string src_e = (tmp / "fault_e.src").string();
    write_random_file(src_e, 40 * kChunkSize + 99, 46);  // two batches, bytes unlike every other file
    wait_repaired();
    before_batch_hook_ = [&](std::size_t batch) {
      if (batch == 1)
        for (int r : {3, 4, 5, 6}) crash_node(r);
    };
    const bool fail_ok = !put_file(src_e, "fault_e.bin");
    before_batch_hook_ = nullptr;
    report(fail_ok && !files_.count("fault_e.bin"), "the upload is refused (write quorum lost) and nothing is committed");
    wait_until([] { return false; }, 0.4);  // let the DELETE messages reach the nodes
    int strays = 0;
    for (int r : {1, 2}) {
      std::error_code ec;
      const fs::path dir = fs::path(data_dir_) / ("node_" + std::to_string(r));
      for (const auto& e : fs::directory_iterator(dir, ec)) {
        if (e.path().extension() != ".chunk") continue;
        if (!chunks_.count(e.path().stem().string())) ++strays;  // a file the metadata does not know
      }
    }
    report(strays == 0, "no chunk file unknown to the metadata on nodes 1 and 2 (" + std::to_string(strays) + " strays)");
    report(restore_and_wait({3, 4, 5, 6}), "zones B and C restored");
    wait_repaired();
    std::remove(src_e.c_str());
  }

  std::printf("final state:\n");
  print_health();
  std::remove(src_a.c_str());
  std::remove(src_b.c_str());
  std::remove(src_d.c_str());
  std::printf(failed ? "FAULTTEST FAILED (%d check(s))\n" : "FAULTTEST PASSED\n", failed);
  return failed ? 1 : 0;
}

// ================================================================ power schedule commands

int Coordinator::add_cut(int zone, double start_wall, double duration) {
  const int id = schedule_.add(zone, start_wall, duration);
  save_schedule();
  log_event("cut_scheduled", -1,
            "id=" + std::to_string(id) + " zone=" + zone_name(zone) +
                " in=" + fmt(start_wall - wall_now(), 1) + " duration=" + fmt(duration, 1));
  return id;
}

// cut <A|B|C> in <seconds> for <seconds>     cut <A|B|C> at HH:MM for <seconds>
bool Coordinator::cmd_cut(const std::vector<std::string>& a) {
  const char* usage = "usage: cut <A|B|C> in <seconds> for <seconds>   or   cut <A|B|C> at HH:MM for <seconds>\n";
  if (a.size() != 6 || a[4] != "for" || (a[2] != "in" && a[2] != "at")) {
    std::printf("%s", usage);
    return false;
  }
  const int zone = parse_zone(a[1]);
  double duration = 0, start = 0;
  if (zone < 0 || !parse_number(a[5], duration) || duration <= 0) {
    std::printf("error: zone must be A, B or C and the duration a positive number of seconds\n%s", usage);
    return false;
  }
  const double w = wall_now();
  if (a[2] == "in") {
    double delay = 0;
    if (!parse_number(a[3], delay) || delay < 0) {
      std::printf("error: 'in' needs a number of seconds (0 or more)\n");
      return false;
    }
    start = w + delay;
  } else if (!parse_clock(a[3], w, start)) {
    std::printf("error: 'at' needs a time like 18:30\n");
    return false;
  }
  const int id = add_cut(zone, start, duration);
  std::printf("cut #%d: zone %c loses power at %s (in %.0f s) for %.0f s", id, zone_name(zone),
              clock_text(start).c_str(), start - w, duration);
  if (precopy_)
    std::printf("; copying starts at %s (lead time %.0f s)\n", clock_text(start - lead_).c_str(), lead_);
  else
    std::printf("; pre-copy is OFF, the coordinator will not prepare\n");
  // Cuts are physical events and are never rejected, but the system cannot live without any power.
  if (schedule_.has_total_blackout(kNumZones))
    std::printf("WARNING: at some moment this schedule leaves no zone powered. One zone must stay on "
                "or the data cannot be served.\n");
  return true;
}

void Coordinator::print_cuts() const {
  const double w = wall_now();
  if (schedule_.list().empty()) {
    std::printf("(no power cuts scheduled)   pre-copy %s, lead time %.0f s\n", precopy_ ? "ON" : "OFF", lead_);
    return;
  }
  std::printf("pre-copy %s, lead time %.0f s\n", precopy_ ? "ON" : "OFF", lead_);
  std::printf("%-4s %-5s %-9s %-8s %s\n", "id", "zone", "off at", "for", "status");
  for (const auto& c : schedule_.list()) {
    char status[96];
    if (w < c.start - lead_)
      std::snprintf(status, sizeof(status), "scheduled: copying starts in %.0f s, power off in %.0f s",
                    c.start - lead_ - w, c.start - w);
    else if (w < c.start)
      std::snprintf(status, sizeof(status), "%s: power off in %.0f s",
                    precopy_ ? "LEAD WINDOW (copying)" : "lead window (ignored: pre-copy off)", c.start - w);
    else if (w < c.end())
      std::snprintf(status, sizeof(status), "POWER OFF, back in %.0f s", c.end() - w);
    else
      std::snprintf(status, sizeof(status), "done");
    std::printf("%-4d %-5c %-9s %-8.0f %s\n", c.id, zone_name(c.zone), clock_text(c.start).c_str(),
                c.duration, status);
  }
}

// power <A|B|C> off|on : an immediate manual cut (or its end), for quick tests.
bool Coordinator::cmd_power(const std::vector<std::string>& a) {
  const int zone = a.size() == 3 ? parse_zone(a[1]) : -1;
  if (zone < 0 || (a[2] != "off" && a[2] != "on")) {
    std::printf("usage: power <A|B|C> off|on\n");
    return false;
  }
  const double w = wall_now();
  if (a[2] == "off") {
    const int id = add_cut(zone, w, 10.0 * 365 * 24 * 3600);  // until `power <zone> on`
    std::printf("zone %c has no power now (cut #%d, until 'power %c on')\n", zone_name(zone), id,
                zone_name(zone));
    if (schedule_.has_total_blackout(kNumZones))
      std::printf("WARNING: no zone is powered any more. One zone must stay on.\n");
  } else {
    const int n = schedule_.stop(zone, w);
    save_schedule();
    std::printf(n ? "power returns to zone %c now\n" : "zone %c had no running cut\n", zone_name(zone));
  }
  return true;
}

// ================================================================ cut test (experiment E1 building block)

// One blackout of zones B and C, measured against the physical state of the nodes.
// Policy `precopy_on` = copy before the cut (Phase 3); off = Phase 2 behaviour (repair after).
// Prints one RESULT line; scripts\cuttest.ps1 runs both modes and compares them.
int Coordinator::cuttest(bool precopy_on, int megabytes, double cut_s, double lead_s) {
  if (world_size_ != kNumStorageNodes + 1) {
    std::printf("cuttest needs all %d processes (run with mpiexec -n %d)\n", kNumStorageNodes + 1,
                kNumStorageNodes + 1);
    return 2;
  }
  int failed = 0;
  auto report = [&](bool ok, const std::string& what) {
    std::printf("  [%s] %s\n", ok ? " ok " : "FAIL", what.c_str());
    std::fflush(stdout);
    if (!ok) ++failed;
  };

  // Scenario (defaults: 10 s cut, 6 s lead; the final E1 in Phase 5 uses 256 MB, 60 s and 30 s).
  // The cut starts lead + 10 s after it is scheduled, so the whole lead window is observed.
  const double kStartIn = lead_s + 10, kDuration = cut_s, kLead = lead_s, kAfter = 8;
  const bool saved_precopy = precopy_;
  const double saved_lead = lead_;
  precopy_ = precopy_on;
  lead_ = kLead;

  fs::path tmp = fs::path(data_dir_) / "tmp";
  fs::create_directories(tmp);
  auto tpath = [&](const char* n) { return (tmp / n).string(); };
  const std::string src_big = tpath("cut_big.src"), src_probe = tpath("cut_probe.src"),
                    out_mid = tpath("cut_mid.out"), out_probe = tpath("cut_probe.out"),
                    out_end = tpath("cut_end.out");
  write_random_file(src_big, std::size_t(megabytes) * kChunkSize + 777, 61);
  write_random_file(src_probe, 4 * kChunkSize + 5, 62);

  std::printf("cuttest: pre-copy %s, %d MB file + 4 MB probe file; zones B and C lose power for %.0f s, "
              "%.0f s from the start of the test; lead time %.0f s\n",
              precopy_on ? "ON" : "OFF", megabytes, kDuration, kStartIn, kLead);

  report(put_file(src_big, "cut_big.bin"), "upload cut_big.bin");
  report(put_file(src_probe, "cut_probe.bin"), "upload cut_probe.bin");
  auto three_zones = [&](const char* name) {
    for (const auto& h : files_[name].chunks) {
      const ChunkInfo& ci = chunks_[h];
      std::set<int> z;
      for (int r : ci.replicas)
        if (staying(r)) z.insert(zone_of(r));
      if (live_count(ci) < 3 || z.size() < 3) return false;
    }
    return true;
  };
  report(three_zones("cut_big.bin") && three_zones("cut_probe.bin"),
         "before the cut every chunk has 3 copies in 3 zones");

  // Hashes of the files used here (to check the copies on disk later).
  std::vector<std::string> test_chunks = files_["cut_big.bin"].chunks;
  test_chunks.insert(test_chunks.end(), files_["cut_probe.bin"].chunks.begin(),
                     files_["cut_probe.bin"].chunks.end());
  std::sort(test_chunks.begin(), test_chunks.end());
  test_chunks.erase(std::unique(test_chunks.begin(), test_chunks.end()), test_chunks.end());

  // Baseline of the counters, then schedule the blackout.
  wait_until([&] { return fully_repaired(); }, 5.0);
  poll_events();
  max_poll_gap_ = 0;
  stalls_ = 0;
  const double risk0 = at_risk_seconds_, unavail0 = unavail_seconds_, under0 = under_full_seconds_;
  const uint64_t pc_copies0 = precopy_copies_, pc_bytes0 = precopy_bytes_;
  const int repairs0 = repairs_done_, trim0 = trimmed_total_;
  last_protected_seconds_ = -1;
  unprotected_at_cut_ = -1;
  last_power_off_t_ = last_power_on_t_ = -1;

  const double t_sched = now(), w_sched = wall_now();
  const int cut_b = add_cut(1, w_sched + kStartIn, kDuration);
  const int cut_c = add_cut(2, w_sched + kStartIn, kDuration);
  const double t_start = t_sched + kStartIn, t_end = t_start + kDuration;
  std::printf("  scheduled cuts #%d and #%d; probing reads once per second until %.0f s after the power returns\n",
              cut_b, cut_c, kAfter);

  // Probe loop: one read of the small file per second, plus one full download in the middle of the cut.
  struct Probe {
    int n = 0, ok = 0, degraded = 0, timeouts = 0, failed = 0;
    double lat_sum = 0, lat_max = 0;
  } pr;
  bool mid_done = false, mid_ok = true;
  double next_probe = now(), next_sample = now();
  const double stop_at = t_end + kAfter;
  while (now() < stop_at) {
    const double t = now();
    if (t >= next_sample) {
      // Timeline for the E1 plot: chunks by number of POWERED copies (the physical truth).
      int c[4] = {0, 0, 0, 0};
      for (const auto& kv : chunks_) ++c[std::min(3, powered_count(kv.second))];
      std::printf("SAMPLE t=%.2f c0=%d c1=%d c2=%d c3=%d\n", t - t_start, c[0], c[1], c[2], c[3]);
      std::fflush(stdout);  // one line per second also tells a watcher that the coordinator is alive
      next_sample = std::max(next_sample + 1.0, now());
    }
    if (t >= next_probe) {
      GetStats st;
      const double a = now();
      const bool good = get_file("cut_probe.bin", out_probe, st) && files_equal(src_probe, out_probe);
      const double lat = now() - a;
      ++pr.n;
      pr.lat_sum += lat;
      pr.lat_max = std::max(pr.lat_max, lat);
      if (!good) ++pr.failed;
      if (st.timeouts > 0) ++pr.timeouts;
      if (st.degraded > 0) ++pr.degraded;
      if (good && st.timeouts == 0 && st.degraded == 0) ++pr.ok;
      next_probe = std::max(next_probe + 1.0, now());
    } else if (!mid_done && t >= t_start + 5) {
      mid_done = true;
      GetStats st;
      mid_ok = get_file("cut_big.bin", out_mid, st) && files_equal(src_big, out_mid);
      std::printf("  download in the middle of the cut: %s (%.2f s%s%s)\n", mid_ok ? "identical" : "WRONG",
                  st.seconds, st.timeouts ? ", with timeouts" : "", st.degraded ? ", degraded" : "");
    } else {
      poll_events();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
  poll_events();

  const double risk = at_risk_seconds_ - risk0, unavail = unavail_seconds_ - unavail0,
               under = under_full_seconds_ - under0;
  report(last_power_off_t_ >= t_start - 0.5 && last_power_off_t_ <= t_start + 1.5,
         "zones B and C lost power at the scheduled time (" + fmt(last_power_off_t_ - t_start, 2) +
             " s late)");
  report(last_power_on_t_ >= t_end - 0.5 && last_power_on_t_ <= t_end + 1.5,
         "the power came back at the scheduled time (" + fmt(last_power_on_t_ - t_end, 2) + " s late)");
  report(unavail <= 0.05, "no chunk was ever without a powered copy (" + fmt(unavail, 2) + " chunk-seconds)");
  report(mid_ok, "download in the middle of the cut is byte-identical");
  report(pr.failed == 0, "no probe read failed");

  // After the quiet period the surplus copies must be gone: exactly 3 copies in 3 zones.
  auto exactly_three = [&]() {
    if (!repairs_.empty()) return false;
    for (const auto& h : test_chunks) {
      const ChunkInfo& ci = chunks_[h];
      std::set<int> z;
      for (int r : ci.replicas) z.insert(zone_of(r));
      if (ci.replicas.size() != 3 || z.size() != 3 || live_count(ci) != 3) return false;
      int on_disk = 0;  // the DELETE must really have removed the file
      for (int r = 1; r < world_size_; ++r)
        on_disk += fs::exists(fs::path(data_dir_) / ("node_" + std::to_string(r)) / (h + ".chunk")) ? 1 : 0;
      if (on_disk != 3) return false;
    }
    return true;
  };
  const bool trimmed_ok = wait_until(exactly_three, 90.0);
  report(trimmed_ok, "after the quiet period every chunk is back to exactly 3 copies in 3 zones (" +
                         fmt(now() - t_end, 1) + " s after the power returned)");
  bool all_up = true;
  for (int r = 1; r < world_size_; ++r) all_up = all_up && up(r);
  report(all_up, "all 6 nodes are alive again");
  GetStats st_end;
  report(get_file("cut_big.bin", out_end, st_end) && files_equal(src_big, out_end),
         "final download is byte-identical");

  const int nchunks = static_cast<int>(chunks_.size());
  std::printf("RESULT mode=%s chunks=%d at_risk_chunk_s=%.2f unavail_chunk_s=%.2f under3_chunk_s=%.2f "
              "probes=%d probes_ok=%d probe_degraded=%d probe_timeouts=%d probe_failed=%d "
              "lat_avg_ms=%.0f lat_max_ms=%.0f precopy_copies=%llu precopy_mb=%.1f repair_copies=%d "
              "trimmed=%d protected_s=%.2f unprotected_at_cut=%d mb=%d cut_s=%.0f lead_s=%.0f start_s=%.0f "
              "max_poll_gap_s=%.2f stalls=%d\n",
              precopy_on ? "on" : "off", nchunks, risk, unavail, under, pr.n, pr.ok, pr.degraded,
              pr.timeouts, pr.failed, pr.n ? 1000.0 * pr.lat_sum / pr.n : 0.0, 1000.0 * pr.lat_max,
              (unsigned long long)(precopy_copies_ - pc_copies0),
              mb(double(precopy_bytes_ - pc_bytes0)), repairs_done_ - repairs0, trimmed_total_ - trim0,
              last_protected_seconds_, unprotected_at_cut_, megabytes, kDuration, kLead, kStartIn,
              max_poll_gap_, stalls_);

  schedule_.remove(cut_b);
  schedule_.remove(cut_c);
  save_schedule();
  precopy_ = saved_precopy;
  lead_ = saved_lead;
  for (const auto& f : {src_big, src_probe, out_mid, out_probe, out_end}) std::remove(f.c_str());
  std::printf(failed ? "CUTTEST FAILED (%d check(s))\n" : "CUTTEST PASSED\n", failed);
  return failed ? 1 : 0;
}

// ================================================================ benchmarks (Phase 5)

uint64_t Coordinator::disk_bytes() const {
  uint64_t total = 0;
  std::error_code ec;
  for (int r = 1; r < world_size_; ++r) {
    const fs::path dir = fs::path(data_dir_) / ("node_" + std::to_string(r));
    if (!fs::exists(dir, ec)) continue;
    for (const auto& e : fs::directory_iterator(dir, ec))
      if (e.is_regular_file(ec) && e.path().extension() == ".chunk") total += e.file_size(ec);
  }
  return total;
}

// E3 / E4: upload, download (compared byte by byte), bytes on disk, delete; one RESULT line per run.
// Every run uses different bytes, so no chunk of an earlier run can be reused.
int Coordinator::bench(int megabytes, int runs) {
  fs::path tmp = fs::path(data_dir_) / "tmp";
  fs::create_directories(tmp);
  const std::string src = (tmp / "bench.src").string(), out = (tmp / "bench.out").string();
  const int nodes = world_size_ - 1;
  const int copies = std::min(replicas_, nodes);
  std::printf("bench: %d MB, %d run(s), %d storage node(s), %d cop%s per chunk, %d OpenMP threads\n",
              megabytes, runs, nodes, copies, copies == 1 ? "y" : "ies", omp_get_max_threads());
  int failed = 0;
  for (int run = 1; run <= runs; ++run) {
    write_random_file(src, std::size_t(megabytes) * kChunkSize, 700 + uint64_t(run));
    const std::string name = "bench_" + std::to_string(run) + ".bin";
    PutStats ps;
    GetStats gs;
    const bool put_ok = put_file(src, name, &ps);
    const bool get_ok = put_ok && get_file(name, out, gs) && files_equal(src, out);
    const double disk = mb(double(disk_bytes()));
    int freed = 0;
    if (put_ok) delete_file(name, freed);
    wait_until([] { return false; }, 0.3);  // let the DELETEs reach the nodes
    if (!put_ok || !get_ok) ++failed;
    std::printf("RESULT run=%d nodes=%d replicas=%d threads=%d mb=%d ok=%d put_s=%.3f put_mbps=%.1f "
                "hash_s=%.3f get_s=%.3f get_mbps=%.1f disk_mb=%.1f max_poll_gap_s=%.2f\n",
                run, nodes, copies, omp_get_max_threads(), megabytes, put_ok && get_ok ? 1 : 0, ps.seconds,
                ps.seconds > 0 ? megabytes / ps.seconds : 0.0, ps.hash_seconds, gs.seconds,
                gs.seconds > 0 ? megabytes / gs.seconds : 0.0, disk, max_poll_gap_);
    max_poll_gap_ = 0;
    std::fflush(stdout);
  }
  std::remove(src.c_str());
  std::remove(out.c_str());
  std::printf(failed ? "BENCH FAILED (%d run(s))\n" : "BENCH PASSED\n", failed);
  return failed ? 1 : 0;
}

// E5: crash one node that holds part of <MB> of data; measure crash -> declared dead (detection)
// and dead -> every chunk back to its copies (repair). Prints one RESULT line.
int Coordinator::recoverytest(int megabytes, int rank) {
  if (world_size_ != kNumStorageNodes + 1) {
    std::printf("recoverytest needs all %d processes (run with mpiexec -n %d)\n", kNumStorageNodes + 1,
                kNumStorageNodes + 1);
    return 2;
  }
  if (rank < 1 || rank >= world_size_) {
    std::printf("error: give a storage node rank between 1 and %d\n", world_size_ - 1);
    return 2;
  }
  fs::path tmp = fs::path(data_dir_) / "tmp";
  fs::create_directories(tmp);
  const std::string src = (tmp / "rec.src").string(), out = (tmp / "rec.out").string();
  write_random_file(src, std::size_t(megabytes) * kChunkSize, 81);
  std::printf("recoverytest: %d MB, crash node %d\n", megabytes, rank);
  int failed = 0;
  auto report = [&](bool ok, const std::string& what) {
    std::printf("  [%s] %s\n", ok ? " ok " : "FAIL", what.c_str());
    std::fflush(stdout);
    if (!ok) ++failed;
  };
  report(put_file(src, "rec.bin"), "upload rec.bin");
  report(wait_until([&] { return fully_repaired(); }, 10.0), "every chunk has its copies before the crash");

  int held = 0;
  double held_mb = 0;
  for (const auto& kv : chunks_)
    if (std::find(kv.second.replicas.begin(), kv.second.replicas.end(), rank) != kv.second.replicas.end()) {
      ++held;
      held_mb += mb(double(kv.second.size));
    }
  const int repairs0 = repairs_done_, failed0 = repairs_failed_;

  max_poll_gap_ = 0;  // the gap statistic covers the measured part only
  const double t_crash = now();
  crash_node(rank);
  const bool dead = wait_until([&] { return !up(rank); }, 10.0);
  const double t_dead = now();
  report(dead, "node " + std::to_string(rank) + " declared dead (" + fmt(t_dead - t_crash, 2) + " s)");
  const bool repaired = dead && wait_until([&] { return fully_repaired(); }, 120.0);
  const double t_rep = now();
  report(repaired, "every chunk back to its copies (" + fmt(t_rep - t_dead, 2) + " s after detection)");
  GetStats gs;
  report(get_file("rec.bin", out, gs) && files_equal(src, out), "download after the repair is byte-identical");

  const int copies = repairs_done_ - repairs0;
  std::printf("RESULT mb=%d rank=%d chunks_on_node=%d mb_on_node=%.1f detect_s=%.3f repair_s=%.3f total_s=%.3f "
              "copies_made=%d repairs_failed=%d repair_mbps=%.1f max_poll_gap_s=%.2f\n",
              megabytes, rank, held, held_mb, t_dead - t_crash, repaired ? t_rep - t_dead : -1.0,
              repaired ? t_rep - t_crash : -1.0, copies, repairs_failed_ - failed0,
              repaired && t_rep > t_dead ? held_mb / (t_rep - t_dead) : 0.0, max_poll_gap_);

  restore_node(rank);
  report(wait_until([&] { return up(rank); }, 8.0), "node " + std::to_string(rank) + " restored");
  std::remove(src.c_str());
  std::remove(out.c_str());
  std::printf(failed ? "RECOVERYTEST FAILED (%d check(s))\n" : "RECOVERYTEST PASSED\n", failed);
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
                "  rm <name>             delete a file (chunks no other file uses are freed)\n"
                "  ls                    list stored files\n"
                "  status                per-node chunk counts\n"
                "  nodes                 node states (ALIVE/LEAVING/OFF/DEAD) and last heartbeat\n"
                "  health                copies that stay on, repairs, protection, chunk-seconds\n"
                "  crash <rank>          simulate a node failure\n"
                "  restore <rank>        bring a crashed node back\n"
                "  cut <A|B|C> in <s> for <s>   schedule a power cut (zone loses power in <s> seconds)\n"
                "  cut <A|B|C> at HH:MM for <s> the same at a wall-clock time\n"
                "  cuts                  the schedule, with countdowns\n"
                "  uncut <id>            remove a cut (a running cut ends now)\n"
                "  lead [seconds]        show or set the lead time: copying starts this long before a cut\n"
                "  precopy [on|off]      copy before a cut (on) or ignore the schedule (off)\n"
                "  power <A|B|C> off|on  immediate manual cut of a zone, or its end\n"
                "  wait <seconds>        keep running (heartbeats, repairs) for a while\n"
                "  selftest [MB]         upload/download/corruption check (default 16 MB)\n"
                "  faulttest [MB]        crash/repair scenarios, needs 7 processes (default 16 MB)\n"
                "  cuttest <on|off> [MB] [cut_s] [lead_s]  one blackout of B and C, measured; needs 7\n"
                "                        processes (default 48 MB, 10 s cut, 6 s lead)\n"
                "  bench [MB] [runs]     upload/download throughput, then delete (default 64 MB, 1 run)\n"
                "  recoverytest [MB] [rank]  crash a node, time detection and repair; needs 7 processes\n"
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
  } else if (cmd == "rm" && a.size() >= 2) {
    int freed = 0;
    if (!delete_file(a[1], freed)) rc = 1;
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
  } else if (cmd == "cut") {
    rc = cmd_cut(a) ? 0 : 2;
  } else if (cmd == "cuts") {
    print_cuts();
  } else if (cmd == "uncut" && a.size() >= 2) {
    const int id = std::atoi(a[1].c_str());
    if (schedule_.remove(id)) {
      save_schedule();
      log_event("cut_removed", -1, "id=" + std::to_string(id));
      std::printf("cut #%d removed\n", id);
    } else {
      std::printf("error: no cut with id %d (see 'cuts')\n", id);
      rc = 2;
    }
  } else if (cmd == "lead") {
    double v = 0;
    if (a.size() >= 2) {
      if (parse_number(a[1], v) && v >= 0) lead_ = v;
      else { std::printf("usage: lead <seconds>\n"); rc = 2; }
    }
    std::printf("lead time: %.0f s\n", lead_);
  } else if (cmd == "precopy") {
    if (a.size() >= 2 && (a[1] == "on" || a[1] == "off")) {
      precopy_ = a[1] == "on";
      if (!precopy_) std::fill(leaving_.begin(), leaving_.end(), 0);
      log_event(precopy_ ? "precopy_on" : "precopy_off", -1, "");
    } else if (a.size() >= 2) {
      std::printf("usage: precopy on|off\n");
      rc = 2;
    }
    std::printf("pre-copy is %s%s\n", precopy_ ? "ON" : "OFF",
                precopy_ ? " (the coordinator copies chunks before a scheduled cut)"
                         : " (the schedule is executed but the coordinator ignores it)");
  } else if (cmd == "power") {
    rc = cmd_power(a) ? 0 : 2;
  } else if (cmd == "cuttest" && a.size() >= 2 && (a[1] == "on" || a[1] == "off")) {
    int m = a.size() >= 3 ? std::max(1, std::atoi(a[2].c_str())) : 48;
    double cut_s = a.size() >= 4 ? std::atof(a[3].c_str()) : 10;
    double lead_s = a.size() >= 5 ? std::atof(a[4].c_str()) : 6;
    if (cut_s < 1 || lead_s < 1) {
      std::printf("usage: cuttest <on|off> [MB] [cut seconds >= 1] [lead seconds >= 1]\n");
      rc = 2;
    } else {
      rc = cuttest(a[1] == "on", m, cut_s, lead_s);
    }
  } else if (cmd == "bench") {
    int m = a.size() >= 2 ? std::max(1, std::atoi(a[1].c_str())) : 64;
    int runs = a.size() >= 3 ? std::max(1, std::atoi(a[2].c_str())) : 1;
    rc = bench(m, runs);
  } else if (cmd == "recoverytest") {
    int m = a.size() >= 2 ? std::max(1, std::atoi(a[1].c_str())) : 64;
    int r = a.size() >= 3 ? std::atoi(a[2].c_str()) : 3;
    rc = recoverytest(m, r);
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
  if (!nodes_ready()) {
    shutdown_nodes();
    drain_stray_messages();
    return 2;
  }
  auto iq = std::make_shared<InputQueue>();
  bool interactive = false, echo = false;
  if (replicas_ != kReplicationFactor) {
    std::printf("note: %d cop%s per chunk (--replicas, for experiments)\n", replicas_, replicas_ == 1 ? "y" : "ies");
    if (!chunks_.empty())
      std::printf("warning: this data folder already holds chunks stored with another replication factor;\n"
                  "         repair and trimming will change their copies. Use a fresh --data-dir.\n");
  }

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

  if (bridge_port_ > 0) {
    bridge_ = std::make_unique<Bridge>();
    std::string err;
    if (!bridge_->start(bridge_port_, err)) {
      std::printf("error: bridge: %s\n", err.c_str());
      bridge_.reset();
      shutdown_nodes();
      return 2;
    }
    std::printf("bridge listening on 127.0.0.1:%d (stops on 'quit' or the bridge op 'shutdown')\n",
                bridge_->port());
    log_event("bridge_start", -1, "port=" + std::to_string(bridge_->port()));
  }

  int rc = 0;
  for (;;) {
    poll_events();
    if (quit_requested_) break;

    if (!heavy_q_.empty()) {  // put / get / delete from the dashboard, one at a time
      Bridge::Request r = std::move(heavy_q_.front());
      heavy_q_.pop_front();
      bridge_->reply(r.conn, handle_request(r.msg));
      continue;
    }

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
    } else if (finished && !bridge_) {  // with a bridge, the end of stdin does not stop us (D-032)
      break;
    } else {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  finish_repairs(15.0);  // never leave a half-finished copy behind
  if (bridge_) bridge_->stop();
  if (meta_dirty_) save_metadata();
  log_event("coordinator_stop", -1, "");
  shutdown_nodes();
  drain_stray_messages();
  return rc;
}

}  // namespace shardvault
