// ChunkStore round-trip test in a temporary directory.
#include <cstdio>
#include <filesystem>
#include <vector>

#include "shardvault/chunk_store.hpp"
#include "shardvault/sha256.hpp"

using namespace shardvault;
namespace fs = std::filesystem;

static int failures = 0;
static void expect(bool cond, const char* what) {
  std::printf("[%s] %s\n", cond ? " ok " : "FAIL", what);
  if (!cond) ++failures;
}

int main() {
  fs::path dir = fs::temp_directory_path() / "shardvault_test_store";
  fs::remove_all(dir);

  {
    ChunkStore store(dir);
    std::vector<uint8_t> data(5000);
    for (std::size_t i = 0; i < data.size(); ++i) data[i] = uint8_t(i * 7);
    std::string h = sha256_hex(data.data(), data.size());

    expect(!store.has(h), "chunk absent before put");
    expect(store.put(h, data.data(), data.size()), "put succeeds");
    expect(store.has(h), "chunk present after put");

    std::vector<uint8_t> back;
    expect(store.get(h, back) && back == data, "get returns identical bytes");

    // Overwriting a damaged copy heals it.
    std::vector<uint8_t> bad(data.size(), 0xFF);
    store.put(h, bad.data(), bad.size());
    store.get(h, back);
    expect(sha256_hex(back.data(), back.size()) != h, "damaged copy is detectable by hash");
    expect(store.put(h, data.data(), data.size()), "re-put overwrites");
    store.get(h, back);
    expect(sha256_hex(back.data(), back.size()) == h, "copy healed after re-put");

    expect(store.remove(h) && !store.has(h), "remove deletes the chunk file");
    expect(!store.remove(h), "removing an absent chunk reports false, no crash");
    expect(store.put(h, data.data(), data.size()) && store.has(h), "a removed chunk can be stored again");

    { std::ofstream(dir / "half.chunk.tmp") << "x"; }
    expect(store.list() == std::vector<std::string>{h}, "list returns the stored chunk ids, not unfinished files");

    std::vector<uint8_t> none;
    expect(!store.get(std::string(64, '0'), none), "get of unknown chunk fails");

    std::vector<uint8_t> empty;
    std::string eh = sha256_hex(nullptr, 0);
    expect(store.put(eh, empty.data(), 0) && store.get(eh, back) && back.empty(),
           "empty chunk round-trips");
  }
  fs::remove_all(dir);

  std::printf(failures ? "%d test(s) FAILED\n" : "all tests passed\n", failures);
  return failures ? 1 : 0;
}
