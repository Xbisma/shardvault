#include "shardvault/storage_node.hpp"

#include <mpi.h>

#include <chrono>
#include <cstdio>
#include <memory>
#include <thread>

#include "shardvault/chunk_store.hpp"
#include "shardvault/config.hpp"
#include "shardvault/protocol.hpp"
#include "shardvault/sha256.hpp"

namespace shardvault {

namespace {

using Clock = std::chrono::steady_clock;

// All sends from a node are non-blocking. A blocking MPI_Send of a 1 MB chunk waits until the
// receiver posts a matching receive; if two nodes pushed chunks to each other at the same time
// (repairs), both would wait forever. Buffers stay alive until MPI reports completion.
class AsyncSender {
 public:
  void send(int dest, int tag, std::vector<uint8_t>&& msg) {
    Item it;
    it.buf = std::make_unique<std::vector<uint8_t>>(std::move(msg));
    MPI_Isend(it.buf->data(), static_cast<int>(it.buf->size()), MPI_BYTE, dest, tag,
              MPI_COMM_WORLD, &it.req);
    items_.push_back(std::move(it));
  }

  void reap() {
    for (std::size_t i = 0; i < items_.size();) {
      int done = 0;
      MPI_Test(&items_[i].req, &done, MPI_STATUS_IGNORE);
      if (done) {
        items_.erase(items_.begin() + static_cast<std::ptrdiff_t>(i));
      } else {
        ++i;
      }
    }
  }

  bool busy() const { return !items_.empty(); }

  // Wait (bounded) for the remaining sends before the node exits.
  void drain(double seconds) {
    auto deadline = Clock::now() + std::chrono::duration<double>(seconds);
    while (!items_.empty() && Clock::now() < deadline) {
      reap();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

 private:
  struct Item {
    MPI_Request req;
    std::unique_ptr<std::vector<uint8_t>> buf;
  };
  std::vector<Item> items_;
};

struct Node {
  int rank;
  ChunkStore store;
  AsyncSender out;
  bool crashed = false;  // simulated failure: ignore everything, send no heartbeats
};

MsgHeader read_header(const std::vector<uint8_t>& msg) {
  MsgHeader h;
  std::memcpy(&h, msg.data(), kHeaderSize);
  return h;
}

bool payload_ok(const std::vector<uint8_t>& msg, const MsgHeader& h) {
  return msg.size() == kHeaderSize + h.size &&
         sha256_hex(msg.data() + kHeaderSize, h.size) == get_hash(h);
}

void send_heartbeat(Node& n) {
  n.out.send(kCoordinatorRank, kTagHeartbeat,
             pack_message(make_header(std::string(kHashLen, '0'), 0, 0)));
}

// Tells the coordinator which chunks are on this disk, so it can delete the ones it no longer knows
// (a DELETE that was sent while this node was down never arrived).
void send_inventory(Node& n) {
  std::string ids;
  for (const std::string& id : n.store.list())
    if (id.size() == kHashLen) ids += id;
  MsgHeader h = make_header(std::string(kHashLen, '0'), static_cast<uint32_t>(ids.size()), 0);
  n.out.send(kCoordinatorRank, kTagInventory,
             pack_message(h, reinterpret_cast<const uint8_t*>(ids.data()), ids.size()));
}

// Coordinator -> node: store a chunk.
void handle_put(Node& n, const std::vector<uint8_t>& msg) {
  MsgHeader req = read_header(msg);
  int32_t status = kOk;
  if (msg.size() != kHeaderSize + req.size) {
    status = kIoError;  // truncated message
  } else if (!payload_ok(msg, req)) {
    status = kHashMismatch;  // never store bytes that do not match their id
  } else if (!n.store.put(get_hash(req), msg.data() + kHeaderSize, req.size)) {
    status = kIoError;
  }
  n.out.send(kCoordinatorRank, kTagPutAck, pack_message(make_header(get_hash(req), 0, req.seq, status)));
}

// Coordinator -> node: send a chunk back.
void handle_get(Node& n, const std::vector<uint8_t>& msg) {
  MsgHeader req = read_header(msg);
  std::vector<uint8_t> data;
  if (n.store.get(get_hash(req), data)) {
    MsgHeader rep = make_header(get_hash(req), static_cast<uint32_t>(data.size()), req.seq, kOk);
    n.out.send(kCoordinatorRank, kTagChunkData, pack_message(rep, data.data(), data.size()));
  } else {
    n.out.send(kCoordinatorRank, kTagChunkData,
               pack_message(make_header(get_hash(req), 0, req.seq, kNotFound)));
  }
}

// Coordinator -> node: drop a surplus copy (trimming). No reply: a lost message only leaves a
// harmless stray file, because the coordinator has already removed the node from the metadata.
void handle_delete(Node& n, const std::vector<uint8_t>& msg) {
  n.store.remove(get_hash(read_header(msg)));
}

// Coordinator -> this node (the source): push a copy of a chunk to node `req.reserved`.
void handle_replicate(Node& n, const std::vector<uint8_t>& msg) {
  MsgHeader req = read_header(msg);
  const int target = static_cast<int>(req.reserved);
  std::vector<uint8_t> data;
  if (target > 0 && n.store.get(get_hash(req), data)) {
    MsgHeader push = make_header(get_hash(req), static_cast<uint32_t>(data.size()), req.seq, kOk);
    n.out.send(target, kTagReplicaPush, pack_message(push, data.data(), data.size()));
  } else {
    // Tell the coordinator right away so it can retry with another source.
    n.out.send(kCoordinatorRank, kTagReplicaAck,
               pack_message(make_header(get_hash(req), 0, req.seq, kNotFound)));
  }
}

// Another node -> this node (the target): store a copy, then confirm to the coordinator.
void handle_replica_push(Node& n, const std::vector<uint8_t>& msg) {
  MsgHeader req = read_header(msg);
  int32_t status = kOk;
  if (msg.size() != kHeaderSize + req.size) {
    status = kIoError;
  } else if (!payload_ok(msg, req)) {
    status = kHashMismatch;  // the source copy was damaged: the repair will be retried elsewhere
  } else if (!n.store.put(get_hash(req), msg.data() + kHeaderSize, req.size)) {
    status = kIoError;
  }
  n.out.send(kCoordinatorRank, kTagReplicaAck,
             pack_message(make_header(get_hash(req), 0, req.seq, status)));
}

}  // namespace

void run_storage_node(int rank, const std::string& data_dir) {
  Node node{rank, ChunkStore(std::filesystem::path(data_dir) / ("node_" + std::to_string(rank))),
            {}, false};

  const auto hb_interval = std::chrono::milliseconds(kHeartbeatIntervalMs);
  auto next_heartbeat = Clock::now();
  send_inventory(node);  // the coordinator waits for this one before it starts

  for (;;) {
    node.out.reap();

    if (!node.crashed && Clock::now() >= next_heartbeat) {
      send_heartbeat(node);
      next_heartbeat = Clock::now() + hb_interval;
    }

    // Poll instead of a blocking MPI_Probe: MS-MPI busy-waits in blocking calls, and six
    // idle nodes spinning at 100% CPU would steal cores from the coordinator's OpenMP threads.
    MPI_Status st;
    int flag = 0;
    MPI_Iprobe(MPI_ANY_SOURCE, MPI_ANY_TAG, MPI_COMM_WORLD, &flag, &st);
    if (!flag) {
      // A large non-blocking send only advances while we call into MPI, so keep spinning
      // (yield) while one is in flight; sleep only when the node is really idle.
      if (node.out.busy()) {
        std::this_thread::yield();
      } else {
        std::this_thread::sleep_for(std::chrono::microseconds(100));
      }
      continue;
    }

    int count = 0;
    MPI_Get_count(&st, MPI_BYTE, &count);
    std::vector<uint8_t> msg(static_cast<std::size_t>(count));
    MPI_Recv(msg.data(), count, MPI_BYTE, st.MPI_SOURCE, st.MPI_TAG, MPI_COMM_WORLD,
             MPI_STATUS_IGNORE);
    const int tag = st.MPI_TAG;

    if (tag == kTagShutdown) break;

    if (tag == kTagControl && msg.size() >= kHeaderSize) {
      MsgHeader h = read_header(msg);
      if (h.status == kCtlCrash) {
        node.crashed = true;
      } else if (h.status == kCtlRestore) {
        node.crashed = false;
        send_inventory(node);
        next_heartbeat = Clock::now();  // announce ourselves immediately
      }
      continue;
    }

    if (node.crashed) continue;  // a crashed node reads and ignores everything else
    if (msg.size() < kHeaderSize) continue;

    switch (tag) {
      case kTagPutChunk:
        handle_put(node, msg);
        break;
      case kTagGetChunk:
        handle_get(node, msg);
        break;
      case kTagDelete:
        handle_delete(node, msg);
        break;
      case kTagReplicate:
        handle_replicate(node, msg);
        break;
      case kTagReplicaPush:
        handle_replica_push(node, msg);
        break;
      default:
        std::fprintf(stderr, "node %d: unknown tag %d\n", rank, tag);
    }
  }

  node.out.drain(2.0);
}

}  // namespace shardvault
