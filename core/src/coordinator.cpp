#include "shardvault/coordinator.hpp"

#include <mpi.h>
#include <omp.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>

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

double mb(double bytes) { return bytes / (1024.0 * 1024.0); }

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

}  // namespace

Coordinator::Coordinator(int world_size, std::string data_dir)
    : world_size_(world_size), data_dir_(std::move(data_dir)) {
  fs::create_directories(data_dir_);
  for (int r = 1; r < world_size_; ++r) node_chunks_[r] = 0;
  load_metadata();
}

// ---------------------------------------------------------------- metadata

void Coordinator::load_metadata() {
  std::ifstream in(fs::path(data_dir_) / "metadata.json");
  if (!in) return;
  try {
    json j = json::parse(in);
    for (auto& [name, f] : j.at("files").items()) {
      FileMeta fm;
      fm.size = f.at("size");
      fm.version = f.at("version");
      for (auto& c : f.at("chunks")) {
        ChunkMeta cm;
        cm.hash = c.at("hash");
        cm.size = c.at("size");
        cm.replicas = c.at("replicas").get<std::vector<int>>();
        for (int r : cm.replicas) node_chunks_[r]++;
        fm.chunks.push_back(std::move(cm));
      }
      files_[name] = std::move(fm);
    }
  } catch (const std::exception& e) {
    std::fprintf(stderr, "warning: could not read metadata.json (%s); starting empty\n", e.what());
    files_.clear();
    for (auto& kv : node_chunks_) kv.second = 0;
  }
}

void Coordinator::save_metadata() const {
  json files = json::object();
  for (const auto& [name, fm] : files_) {
    json chunks = json::array();
    for (const auto& c : fm.chunks) {
      chunks.push_back({{"hash", c.hash}, {"size", c.size}, {"replicas", c.replicas}});
    }
    files[name] = {{"size", fm.size}, {"version", fm.version}, {"chunks", chunks}};
  }
  json j = {{"files", files}};
  auto tmp = fs::path(data_dir_) / "metadata.json.tmp";
  {
    std::ofstream out(tmp, std::ios::trunc);
    out << j.dump(1);
  }
  std::error_code ec;
  fs::rename(tmp, fs::path(data_dir_) / "metadata.json", ec);
}

// ---------------------------------------------------------------- placement

// One replica per power zone, choosing the least-loaded node inside each zone.
// With fewer than 6 nodes some zones are empty and the chunk gets fewer copies.
std::vector<int> Coordinator::place_chunk() {
  std::vector<int> targets;
  for (int z = 0; z < kNumZones; ++z) {
    int best = -1;
    for (int r = 1; r < world_size_; ++r) {
      if (zone_of(r) != z) continue;
      if (best < 0 || node_chunks_[r] < node_chunks_[best]) best = r;
    }
    if (best >= 0) {
      targets.push_back(best);
      node_chunks_[best]++;  // count now so the next chunk in the batch balances
    }
  }
  return targets;
}

// ---------------------------------------------------------------- PUT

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

  for (std::size_t first = 0; first < total; first += kBatchChunks) {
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

    // 3. Send every chunk to one node in each zone.
    std::vector<std::vector<int>> targets(n);
    std::vector<MPI_Request> reqs;
    int expected_acks = 0;
    for (int i = 0; i < n; ++i) {
      MsgHeader h = make_header(hashes[i], static_cast<uint32_t>(bufs[i].size() - kHeaderSize),
                                static_cast<uint32_t>(i));
      std::memcpy(bufs[i].data(), &h, kHeaderSize);
      targets[i] = place_chunk();
      if (targets[i].empty()) {
        std::printf("error: no storage nodes available\n");
        return false;
      }
      for (int r : targets[i]) {
        MPI_Request req;
        MPI_Isend(bufs[i].data(), static_cast<int>(bufs[i].size()), MPI_BYTE, r, kTagPutChunk,
                  MPI_COMM_WORLD, &req);
        reqs.push_back(req);
        ++expected_acks;
      }
    }

    // 4. Collect all acknowledgements (also drains the slowest replica of each chunk).
    std::vector<std::vector<int>> acked(n);
    for (int k = 0; k < expected_acks; ++k) {
      MPI_Status st;
      auto msg = recv_message(MPI_ANY_SOURCE, kTagPutAck, &st);
      MsgHeader ack;
      std::memcpy(&ack, msg.data(), kHeaderSize);
      if (ack.seq < static_cast<uint32_t>(n) && ack.status == kOk) {
        acked[ack.seq].push_back(st.MPI_SOURCE);
      } else {
        node_chunks_[st.MPI_SOURCE]--;  // that copy was not stored
        std::printf("warning: node %d rejected a chunk (status %d)\n", st.MPI_SOURCE, ack.status);
      }
    }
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
      ChunkMeta cm;
      cm.hash = hashes[i];
      cm.size = static_cast<uint32_t>(bufs[i].size() - kHeaderSize);
      cm.replicas = acked[i];
      fm.chunks.push_back(std::move(cm));
    }
  }

  const double elapsed = MPI_Wtime() - t_start;
  const std::size_t nchunks = fm.chunks.size();
  files_[name] = std::move(fm);
  save_metadata();
  std::printf("stored '%s': %.2f MB, %zu chunks, version %d, %.2f s (%.1f MB/s), hashing %.3f s "
              "on %d OpenMP threads\n",
              name.c_str(), mb(double(size)), nchunks, files_[name].version, elapsed,
              elapsed > 0 ? mb(double(size)) / elapsed : 0.0, hash_time, omp_get_max_threads());
  return true;
}

// ---------------------------------------------------------------- GET

bool Coordinator::get_file(const std::string& name, const std::string& out_path, GetStats& stats) {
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
    uint32_t seq = 0;
    int32_t status = kOk;
    std::vector<uint8_t> data;
    char valid = 0;
  };

  for (std::size_t first = 0; first < total; first += kBatchChunks) {
    const int n = static_cast<int>(std::min<std::size_t>(kBatchChunks, total - first));

    // 1. Ask R replicas of every chunk (start point rotates to spread the load).
    std::vector<std::vector<int>> asked(n);
    std::vector<MsgHeader> hdrs;
    hdrs.reserve(static_cast<std::size_t>(n) * kReadQuorum);
    std::vector<MPI_Request> reqs;
    int expected = 0;
    for (int i = 0; i < n; ++i) {
      const ChunkMeta& c = fm.chunks[first + i];
      const std::size_t m = c.replicas.size();
      for (std::size_t k = 0; k < std::min<std::size_t>(kReadQuorum, m); ++k) {
        int r = c.replicas[(first + i + k) % m];
        asked[i].push_back(r);
        hdrs.push_back(make_header(c.hash, 0, static_cast<uint32_t>(i)));
        MPI_Request req;
        MPI_Isend(&hdrs.back(), static_cast<int>(kHeaderSize), MPI_BYTE, r, kTagGetChunk,
                  MPI_COMM_WORLD, &req);
        reqs.push_back(req);
        ++expected;
      }
    }

    // 2. Receive all replies.
    std::vector<Reply> replies(expected);
    for (int k = 0; k < expected; ++k) {
      MPI_Status st;
      auto msg = recv_message(MPI_ANY_SOURCE, kTagChunkData, &st);
      MsgHeader h;
      std::memcpy(&h, msg.data(), kHeaderSize);
      replies[k].src = st.MPI_SOURCE;
      replies[k].seq = h.seq;
      replies[k].status = h.status;
      replies[k].data.assign(msg.begin() + kHeaderSize, msg.end());
    }
    MPI_Waitall(static_cast<int>(reqs.size()), reqs.data(), MPI_STATUSES_IGNORE);

    // 3. Verify every received copy against its SHA-256 in parallel (OpenMP).
#pragma omp parallel for schedule(dynamic)
    for (int k = 0; k < expected; ++k) {
      Reply& rp = replies[k];
      if (rp.status != kOk || rp.seq >= static_cast<uint32_t>(n)) continue;
      const ChunkMeta& c = fm.chunks[first + rp.seq];
      rp.valid = rp.data.size() == c.size &&
                 sha256_hex(rp.data.data(), rp.data.size()) == c.hash;
    }

    // 4. Pick one valid copy per chunk; fall back to the remaining replicas if needed.
    std::vector<const Reply*> chosen(n, nullptr);
    for (const Reply& rp : replies) {
      if (!rp.valid) {
        ++stats.bad_replicas;
      } else if (!chosen[rp.seq]) {
        chosen[rp.seq] = &rp;
      }
    }
    std::vector<std::vector<uint8_t>> fallback_data(n);
    for (int i = 0; i < n; ++i) {
      if (chosen[i]) continue;
      const ChunkMeta& c = fm.chunks[first + i];
      bool ok = false;
      for (int r : c.replicas) {
        if (std::find(asked[i].begin(), asked[i].end(), r) != asked[i].end()) continue;
        MsgHeader req = make_header(c.hash, 0, static_cast<uint32_t>(i));
        MPI_Send(&req, static_cast<int>(kHeaderSize), MPI_BYTE, r, kTagGetChunk, MPI_COMM_WORLD);
        MPI_Status st;
        auto msg = recv_message(r, kTagChunkData, &st);
        MsgHeader h;
        std::memcpy(&h, msg.data(), kHeaderSize);
        fallback_data[i].assign(msg.begin() + kHeaderSize, msg.end());
        if (h.status == kOk && fallback_data[i].size() == c.size &&
            sha256_hex(fallback_data[i].data(), fallback_data[i].size()) == c.hash) {
          ok = true;
          ++stats.fallbacks;
          break;
        }
        ++stats.bad_replicas;
      }
      if (!ok) {
        std::printf("error: chunk %zu of '%s' is unrecoverable (no valid replica)\n", first + i,
                    name.c_str());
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

// ---------------------------------------------------------------- info commands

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
  for (const auto& [name, fm] : files_)
    for (const auto& c : fm.chunks)
      for (int r : c.replicas) bytes[r] += c.size;
  std::printf("%d storage node(s), %zu file(s), data dir '%s'\n", world_size_ - 1, files_.size(),
              data_dir_.c_str());
  std::printf("%-6s %-5s %8s %10s\n", "rank", "zone", "chunks", "MB");
  for (int r = 1; r < world_size_; ++r) {
    auto cit = node_chunks_.find(r);
    std::printf("%-6d %-5c %8llu %10.2f\n", r, zone_name(zone_of(r)),
                (unsigned long long)(cit == node_chunks_.end() ? 0 : cit->second),
                mb(double(bytes[r])));
  }
}

// ---------------------------------------------------------------- self test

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
  {
    std::mt19937_64 rng(42);
    std::vector<uint64_t> block((1 << 20) / 8);
    std::ofstream o(src, std::ios::binary | std::ios::trunc);
    std::size_t left = size;
    while (left > 0) {
      for (auto& v : block) v = rng();
      std::size_t n = std::min<std::size_t>(left, block.size() * 8);
      o.write(reinterpret_cast<const char*>(block.data()), static_cast<std::streamsize>(n));
      left -= n;
    }
  }
  std::printf("selftest: %.2f MB file on %d storage node(s)\n", mb(double(size)), world_size_ - 1);

  report(put_file(src, "selftest.bin"), "upload (W=2 quorum)");
  const FileMeta& fm = files_["selftest.bin"];

  if (world_size_ == kNumStorageNodes + 1) {
    bool three = true, zones_ok = true;
    for (const auto& c : fm.chunks) {
      three = three && c.replicas.size() == std::size_t(kReplicationFactor);
      int seen = 0;
      for (int r : c.replicas) seen |= 1 << zone_of(r);
      zones_ok = zones_ok && seen == 0b111;
    }
    report(three, "every chunk has 3 replicas");
    report(zones_ok, "the 3 replicas are in 3 different zones");
  }

  GetStats s1;
  bool ok = get_file("selftest.bin", dst, s1);
  report(ok && files_equal(src, dst), "download is byte-identical to the original");
  std::printf("  download: %.2f s (%.1f MB/s)\n", s1.seconds,
              s1.seconds > 0 ? mb(double(size)) / s1.seconds : 0.0);
  report(s1.bad_replicas == 0, "no damaged replicas on a clean read");

  // Damage one stored replica of the first chunk and read again
  // (only meaningful when the chunk has another copy to fall back on).
  if (!fm.chunks.empty() && fm.chunks.front().replicas.size() >= 2) {
    const ChunkMeta& c0 = fm.chunks.front();
    // The first read request of chunk 0 goes to replicas[(0 + 0) % m], so damage that copy.
    int victim = c0.replicas[0];
    fs::path file = fs::path(data_dir_) / ("node_" + std::to_string(victim)) / (c0.hash + ".chunk");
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

// ---------------------------------------------------------------- shell

bool Coordinator::execute(const std::vector<std::string>& a, int& rc) {
  rc = 0;
  if (a.empty()) return true;
  const std::string& cmd = a[0];

  if (cmd == "quit" || cmd == "exit") return false;

  if (cmd == "help") {
    std::printf("commands:\n"
                "  put <path> [name]     store a file (name defaults to the file name)\n"
                "  get <name> <out>      download a file\n"
                "  ls                    list stored files\n"
                "  status                per-node chunk counts\n"
                "  selftest [MB]         upload/download/corruption check (default 16 MB)\n"
                "  quit\n");
  } else if (cmd == "put" && a.size() >= 2) {
    std::string name = a.size() >= 3 ? a[2] : fs::path(a[1]).filename().string();
    rc = put_file(a[1], name) ? 0 : 1;
  } else if (cmd == "get" && a.size() >= 3) {
    GetStats st;
    if (get_file(a[1], a[2], st)) {
      uint64_t sz = files_[a[1]].size;
      std::printf("downloaded '%s' -> %s: %.2f MB in %.2f s (%.1f MB/s), %d damaged replica(s) "
                  "skipped\n",
                  a[1].c_str(), a[2].c_str(), mb(double(sz)), st.seconds,
                  st.seconds > 0 ? mb(double(sz)) / st.seconds : 0.0, st.bad_replicas);
    } else {
      rc = 1;
    }
  } else if (cmd == "ls") {
    list_files();
  } else if (cmd == "status") {
    print_status();
  } else if (cmd == "selftest") {
    int m = a.size() >= 2 ? std::max(1, std::atoi(a[1].c_str())) : 16;
    rc = selftest(m);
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

int Coordinator::run(const std::vector<std::string>& command) {
  int rc = 0;
  if (!command.empty()) {
    execute(command, rc);
  } else {
    std::printf("ShardVault coordinator, %d storage nodes. Type 'help'.\n", world_size_ - 1);
    std::string line;
    for (;;) {
      std::printf("sv> ");
      std::fflush(stdout);
      if (!std::getline(std::cin, line)) break;
      int r = 0;
      if (!execute(tokenize(line), r)) break;
    }
  }
  shutdown_nodes();
  return rc;
}

}  // namespace shardvault
