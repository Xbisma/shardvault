// On-disk chunk storage of one storage node: <root>/<sha256>.chunk
// Header-only and MPI-free so it can be unit-tested on its own.
#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace shardvault {

class ChunkStore {
 public:
  explicit ChunkStore(std::filesystem::path root) : root_(std::move(root)) {
    std::filesystem::create_directories(root_);
  }

  std::filesystem::path path_for(const std::string& hash) const {
    return root_ / (hash + ".chunk");
  }

  // Always rewrites the file (this also heals a damaged copy). The data is written
  // to a temporary file first and renamed, so a chunk is never half-written.
  bool put(const std::string& hash, const uint8_t* data, std::size_t size) {
    auto final_path = path_for(hash);
    auto tmp_path = final_path;
    tmp_path += ".tmp";
    {
      std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
      if (!out) return false;
      out.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
      out.flush();
      if (!out) return false;
    }
    std::error_code ec;
    std::filesystem::rename(tmp_path, final_path, ec);
    return !ec;
  }

  bool get(const std::string& hash, std::vector<uint8_t>& out) const {
    std::ifstream in(path_for(hash), std::ios::binary | std::ios::ate);
    if (!in) return false;
    auto size = in.tellg();
    if (size < 0) return false;
    out.resize(static_cast<std::size_t>(size));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(out.data()), size);
    return static_cast<bool>(in) || size == 0;
  }

  // Deletes the chunk file. Returns true if a file was removed.
  bool remove(const std::string& hash) {
    std::error_code ec;
    return std::filesystem::remove(path_for(hash), ec) && !ec;
  }

  bool has(const std::string& hash) const { return std::filesystem::exists(path_for(hash)); }

  // Ids of all stored chunks (unfinished .tmp files are not chunks).
  std::vector<std::string> list() const {
    std::vector<std::string> ids;
    for (const auto& e : std::filesystem::directory_iterator(root_))
      if (e.path().extension() == ".chunk") ids.push_back(e.path().stem().string());
    return ids;
  }

  const std::filesystem::path& root() const { return root_; }

 private:
  std::filesystem::path root_;
};

}  // namespace shardvault
