// SHA-256 known-answer tests (FIPS 180-2 vectors) + parallel consistency check.
#include <omp.h>

#include <cstdio>
#include <string>
#include <vector>

#include "shardvault/sha256.hpp"

using shardvault::sha256_hex;

static int failures = 0;

static void check(const std::string& name, const std::string& got, const std::string& want) {
  if (got == want) {
    std::printf("[ ok ] %s\n", name.c_str());
  } else {
    std::printf("[FAIL] %s\n  got  %s\n  want %s\n", name.c_str(), got.c_str(), want.c_str());
    ++failures;
  }
}

static std::string hex_of(const std::string& s) {
  return sha256_hex(reinterpret_cast<const uint8_t*>(s.data()), s.size());
}

int main() {
  check("empty", hex_of(""),
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  check("abc", hex_of("abc"),
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  check("448-bit message (two padding blocks)",
        hex_of("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
        "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  check("one million 'a'", hex_of(std::string(1000000, 'a')),
        "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");

  // Hashing inside an OpenMP loop must give the same answers as sequential hashing.
  const int n = 64;
  std::vector<std::string> data(n), seq(n), par(n);
  for (int i = 0; i < n; ++i) data[i] = std::string(1000 + 37 * i, char('a' + i % 26));
  for (int i = 0; i < n; ++i) seq[i] = hex_of(data[i]);
#pragma omp parallel for schedule(dynamic)
  for (int i = 0; i < n; ++i) par[i] = hex_of(data[i]);
  check("parallel == sequential", par == seq ? "same" : "different", "same");

  std::printf(failures ? "%d test(s) FAILED\n" : "all tests passed\n", failures);
  return failures ? 1 : 0;
}
