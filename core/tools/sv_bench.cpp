// Experiment E2: OpenMP hashing speedup, measured alone (no MPI, no disk, no messaging).
//   sv_bench hash <MB> <threads> [reps]
// Builds <MB> pseudo-random 1 MB chunks in memory, then hashes them with the same loop as
// Coordinator::put_file (#pragma omp parallel for schedule(dynamic) over sha256_hex), <reps> times.
// Every parallel pass is compared with a sequential pass, so a wrong result fails (exit code 1).
// Prints one line:  RESULT threads= mb= reps= min_s= mean_s= max_s= mbps= digests_ok=
#include <omp.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "shardvault/config.hpp"
#include "shardvault/sha256.hpp"

using namespace shardvault;

int main(int argc, char** argv) {
  if (argc < 4 || std::string(argv[1]) != "hash") {
    std::fprintf(stderr, "usage: sv_bench hash <MB> <threads> [reps]\n");
    return 2;
  }
  const int megabytes = std::max(1, std::atoi(argv[2]));
  const int threads = std::max(1, std::atoi(argv[3]));
  const int reps = argc >= 5 ? std::max(1, std::atoi(argv[4])) : 5;

  // Deterministic data (same seed every run), one buffer per chunk like an upload batch.
  std::vector<std::vector<uint8_t>> chunks(static_cast<std::size_t>(megabytes));
  uint64_t x = 0x9E3779B97F4A7C15ull;
  for (auto& c : chunks) {
    c.resize(kChunkSize);
    for (auto& b : c) {
      x ^= x << 13; x ^= x >> 7; x ^= x << 17;  // xorshift64
      b = static_cast<uint8_t>(x);
    }
  }
  const int n = static_cast<int>(chunks.size());

  // Reference digests, one thread.
  std::vector<std::string> ref(chunks.size());
  for (int i = 0; i < n; ++i) ref[i] = sha256_hex(chunks[i].data(), chunks[i].size());

  omp_set_num_threads(threads);
  bool ok = true;
  {  // warm-up (thread team creation, caches), not timed
    std::vector<std::string> out(chunks.size());
#pragma omp parallel for schedule(dynamic)
    for (int i = 0; i < n; ++i) out[i] = sha256_hex(chunks[i].data(), chunks[i].size());
    ok = out == ref;
  }
  std::vector<double> times;
  for (int r = 0; r < reps; ++r) {
    std::vector<std::string> out(chunks.size());
    const double t0 = omp_get_wtime();
#pragma omp parallel for schedule(dynamic)
    for (int i = 0; i < n; ++i) out[i] = sha256_hex(chunks[i].data(), chunks[i].size());
    times.push_back(omp_get_wtime() - t0);
    ok = ok && out == ref;
  }

  double sum = 0;
  for (double t : times) sum += t;
  const double mn = *std::min_element(times.begin(), times.end());
  const double mx = *std::max_element(times.begin(), times.end());
  const double mean = sum / times.size();
  std::printf("RESULT threads=%d mb=%d reps=%d min_s=%.4f mean_s=%.4f max_s=%.4f mbps=%.1f digests_ok=%d\n",
              threads, megabytes, reps, mn, mean, mx, megabytes / mn, ok ? 1 : 0);
  if (!ok) std::fprintf(stderr, "error: parallel digests differ from the sequential ones\n");
  return ok ? 0 : 1;
}
