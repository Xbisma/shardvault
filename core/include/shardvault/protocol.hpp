// MPI message layout between the coordinator and the storage nodes.
// See docs/protocol.md. Every message is one MPI_BYTE message:
//   [MsgHeader (80 bytes)] [payload: header.size bytes, only for PUT_CHUNK / CHUNK_DATA]
#pragma once

#include <mpi.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace shardvault {

enum Tag : int {
  kTagPutChunk = 1,   // C -> N : store this chunk (header + data)
  kTagPutAck = 2,     // N -> C : header only, status says if it was stored
  kTagGetChunk = 3,   // C -> N : header only (hash)
  kTagChunkData = 4,  // N -> C : header + data (or status != kOk and no data)
  kTagDelete = 5,     // C -> N : header only (hash); the node deletes the file, no reply
  kTagHeartbeat = 6,    // N -> C : header only, every kHeartbeatIntervalMs
  kTagReplicate = 7,    // C -> N(source): copy chunk `hash` to node `reserved`
  kTagReplicaPush = 8,  // N(source) -> N(target): header + chunk bytes
  kTagShutdown = 9,     // C -> N : stop the node loop
  kTagControl = 10,     // C -> N : header.status is a Control command
  kTagReplicaAck = 11,  // N -> C : repair finished (status) or failed
  kTagInventory = 12,   // N -> C : header + the 64-character ids of all chunks on the node's disk;
                        //          sent once at start and every time the node comes back
};

// Simulated failures (header.status of a kTagControl message).
enum Control : int32_t {
  kCtlCrash = 1,    // stop answering and stop sending heartbeats
  kCtlRestore = 2,  // behave normally again (chunks on disk are kept)
};

enum Status : int32_t {
  kOk = 0,
  kNotFound = 1,
  kHashMismatch = 2,
  kIoError = 3,
};

constexpr int kHashLen = 64;  // SHA-256 as hex

struct MsgHeader {
  char hash[kHashLen];  // chunk id = SHA-256 hex of its bytes (not null-terminated)
  uint32_t size;        // payload bytes that follow the header
  int32_t status;       // Status (replies); 0 in requests
  uint32_t seq;         // request id chosen by the coordinator, echoed in the reply
  uint32_t reserved;
};
constexpr std::size_t kHeaderSize = sizeof(MsgHeader);
static_assert(sizeof(MsgHeader) == 80, "MsgHeader must be 80 bytes");

inline void set_hash(MsgHeader& h, const std::string& hex) {
  std::memcpy(h.hash, hex.data(), kHashLen);
}
inline std::string get_hash(const MsgHeader& h) { return std::string(h.hash, kHashLen); }

inline MsgHeader make_header(const std::string& hash, uint32_t size, uint32_t seq,
                             int32_t status = kOk) {
  MsgHeader h;
  std::memset(&h, 0, sizeof(h));
  set_hash(h, hash);
  h.size = size;
  h.status = status;
  h.seq = seq;
  return h;
}

// header + payload in one buffer, ready for MPI_Send / MPI_Isend.
inline std::vector<uint8_t> pack_message(const MsgHeader& h, const uint8_t* data = nullptr,
                                         std::size_t size = 0) {
  std::vector<uint8_t> msg(kHeaderSize + size);
  std::memcpy(msg.data(), &h, kHeaderSize);
  if (size) std::memcpy(msg.data() + kHeaderSize, data, size);
  return msg;
}

// Receive one message of unknown length. `source` may be MPI_ANY_SOURCE.
// Returns the raw bytes; `st` tells the actual source.
inline std::vector<uint8_t> recv_message(int source, int tag, MPI_Status* st) {
  MPI_Probe(source, tag, MPI_COMM_WORLD, st);
  int count = 0;
  MPI_Get_count(st, MPI_BYTE, &count);
  std::vector<uint8_t> msg(static_cast<std::size_t>(count));
  MPI_Recv(msg.data(), count, MPI_BYTE, st->MPI_SOURCE, st->MPI_TAG, MPI_COMM_WORLD,
           MPI_STATUS_IGNORE);
  return msg;
}

}  // namespace shardvault
