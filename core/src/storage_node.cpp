#include "shardvault/storage_node.hpp"

#include <mpi.h>

#include <chrono>
#include <cstdio>
#include <thread>

#include "shardvault/chunk_store.hpp"
#include "shardvault/config.hpp"
#include "shardvault/protocol.hpp"
#include "shardvault/sha256.hpp"

namespace shardvault {

namespace {

void send_reply(int tag, const MsgHeader& hdr, const uint8_t* data, std::size_t size) {
  std::vector<uint8_t> msg(kHeaderSize + size);
  std::memcpy(msg.data(), &hdr, kHeaderSize);
  if (size) std::memcpy(msg.data() + kHeaderSize, data, size);
  MPI_Send(msg.data(), static_cast<int>(msg.size()), MPI_BYTE, kCoordinatorRank, tag,
           MPI_COMM_WORLD);
}

void handle_put(ChunkStore& store, const std::vector<uint8_t>& msg) {
  MsgHeader req;
  std::memcpy(&req, msg.data(), kHeaderSize);
  int32_t status = kOk;
  if (msg.size() != kHeaderSize + req.size) {
    status = kIoError;  // truncated message
  } else {
    const uint8_t* payload = msg.data() + kHeaderSize;
    // The node re-checks the fingerprint: never store bytes that do not match their id.
    if (sha256_hex(payload, req.size) != get_hash(req)) {
      status = kHashMismatch;
    } else if (!store.put(get_hash(req), payload, req.size)) {
      status = kIoError;
    }
  }
  MsgHeader ack = make_header(get_hash(req), 0, req.seq, status);
  send_reply(kTagPutAck, ack, nullptr, 0);
}

void handle_get(const ChunkStore& store, const std::vector<uint8_t>& msg) {
  MsgHeader req;
  std::memcpy(&req, msg.data(), kHeaderSize);
  std::vector<uint8_t> data;
  if (store.get(get_hash(req), data)) {
    MsgHeader rep = make_header(get_hash(req), static_cast<uint32_t>(data.size()), req.seq, kOk);
    send_reply(kTagChunkData, rep, data.data(), data.size());
  } else {
    MsgHeader rep = make_header(get_hash(req), 0, req.seq, kNotFound);
    send_reply(kTagChunkData, rep, nullptr, 0);
  }
}

}  // namespace

void run_storage_node(int rank, const std::string& data_dir) {
  ChunkStore store(std::filesystem::path(data_dir) / ("node_" + std::to_string(rank)));

  for (;;) {
    // Poll instead of a blocking MPI_Probe: MS-MPI busy-waits in blocking calls, and six
    // idle nodes spinning at 100% CPU would steal cores from the coordinator's OpenMP threads.
    MPI_Status st;
    int flag = 0;
    MPI_Iprobe(kCoordinatorRank, MPI_ANY_TAG, MPI_COMM_WORLD, &flag, &st);
    if (!flag) {
      std::this_thread::sleep_for(std::chrono::microseconds(100));
      continue;
    }

    int count = 0;
    MPI_Get_count(&st, MPI_BYTE, &count);
    std::vector<uint8_t> msg(static_cast<std::size_t>(count));
    MPI_Recv(msg.data(), count, MPI_BYTE, kCoordinatorRank, st.MPI_TAG, MPI_COMM_WORLD,
             MPI_STATUS_IGNORE);

    switch (st.MPI_TAG) {
      case kTagPutChunk:
        if (msg.size() >= kHeaderSize) handle_put(store, msg);
        break;
      case kTagGetChunk:
        if (msg.size() >= kHeaderSize) handle_get(store, msg);
        break;
      case kTagShutdown:
        return;
      default:
        std::fprintf(stderr, "node %d: unknown tag %d\n", rank, st.MPI_TAG);
    }
  }
}

}  // namespace shardvault
