// Coordinator (MPI rank 0): metadata, placement, quorum writes/reads, command shell.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace shardvault {

struct ChunkMeta {
  std::string hash;               // SHA-256 hex = chunk id
  uint32_t size = 0;              // bytes
  std::vector<int> replicas;      // ranks that acknowledged the write
};

struct FileMeta {
  uint64_t size = 0;
  int version = 1;                // incremented when a name is overwritten
  std::vector<ChunkMeta> chunks;
};

struct GetStats {
  int bad_replicas = 0;           // copies that were missing or failed the SHA-256 check
  int fallbacks = 0;              // chunks that needed a third replica
  double seconds = 0;
};

class Coordinator {
 public:
  Coordinator(int world_size, std::string data_dir);

  // Runs one command (batch mode) or, if `command` is empty, an interactive shell on stdin.
  // Returns the process exit code. Always shuts the storage nodes down before returning.
  int run(const std::vector<std::string>& command);

 private:
  // Returns false when the shell should stop. `rc` receives a command's exit status.
  bool execute(const std::vector<std::string>& args, int& rc);

  bool put_file(const std::string& path, const std::string& name);
  bool get_file(const std::string& name, const std::string& out_path, GetStats& stats);
  void list_files() const;
  void print_status() const;
  int selftest(int megabytes);

  std::vector<int> place_chunk();  // one node per zone, least-loaded first
  void load_metadata();
  void save_metadata() const;
  void shutdown_nodes();

  int world_size_;
  std::string data_dir_;
  std::map<std::string, FileMeta> files_;
  std::map<int, uint64_t> node_chunks_;  // rank -> number of chunk replicas stored
};

}  // namespace shardvault
