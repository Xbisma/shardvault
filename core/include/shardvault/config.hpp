// ShardVault cluster configuration: ranks, zones and the core constants.
#pragma once

#include <cstddef>

namespace shardvault {

// Rank 0 is the coordinator; ranks 1..6 are storage nodes.
constexpr int kCoordinatorRank = 0;
constexpr int kNumStorageNodes = 6;
constexpr int kNumZones = 3;
constexpr int kNodesPerZone = kNumStorageNodes / kNumZones;

// Storage and quorum settings (see docs/architecture.md)
constexpr std::size_t kChunkSize = 1024 * 1024;  // 1 MB
constexpr int kReplicationFactor = 3;             // N
constexpr int kWriteQuorum = 2;                   // W
constexpr int kReadQuorum = 2;                    // R  (R + W > N)
constexpr int kBatchChunks = 32;                  // chunks in flight per batch (32 MB)

// Failure detection (Phase 2)
constexpr int kHeartbeatIntervalMs = 1000;
constexpr int kHeartbeatTimeoutMs = 3000;
// If the coordinator did not look for the messages for longer than this (half the timeout), the silence it
// measures is its own (Phase 5b): the nodes get a fresh timeout instead of being declared dead.
constexpr double kStallGapSec = kHeartbeatTimeoutMs / 2000.0;

// Timeouts and repair (Phase 2)
constexpr int kRequestTimeoutMs = 2000;    // max silence while waiting for replies to a request
constexpr int kRepairTimeoutMs = 5000;     // a repair that takes longer is retried
constexpr int kMaxConcurrentRepairs = 4;
constexpr int kMaxRepairAttempts = 3;

// Pre-emptive replication lead time for the demo (Phase 3)
constexpr int kPowerCutLeadTimeSec = 30;
// Extra copies are trimmed only after this long without node state changes or repairs.
constexpr double kTrimGraceSec = 10.0;

// Zone of a storage-node rank: ranks 1-2 -> 0 (A), 3-4 -> 1 (B), 5-6 -> 2 (C).
// Returns -1 for the coordinator.
constexpr int zone_of(int rank) {
  return rank == kCoordinatorRank ? -1 : (rank - 1) / kNodesPerZone;
}

constexpr char zone_name(int zone) {
  return zone < 0 ? '-' : static_cast<char>('A' + zone);
}

}  // namespace shardvault
