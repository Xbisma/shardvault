// Pure decision functions for re-replication (no MPI, easy to unit-test).
#pragma once

#include <algorithm>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace shardvault {

struct NodeView {
  int rank = 0;
  int zone = 0;
  bool alive = false;
  uint64_t load = 0;  // chunk copies already stored (used to balance)
};

inline const NodeView* find_node(const std::vector<NodeView>& nodes, int rank) {
  for (const auto& n : nodes)
    if (n.rank == rank) return &n;
  return nullptr;
}

// Number of holders that are alive right now.
inline int live_copies(const std::vector<int>& holders, const std::vector<NodeView>& nodes) {
  int c = 0;
  for (int h : holders) {
    const NodeView* n = find_node(nodes, h);
    if (n && n->alive) ++c;
  }
  return c;
}

// How many live copies a chunk should have: the replication factor, but never more
// than the number of nodes that are up (otherwise it could never be reached).
inline int desired_copies(const std::vector<NodeView>& nodes, int replication_factor) {
  int alive = 0;
  for (const auto& n : nodes) alive += n.alive ? 1 : 0;
  return std::min(replication_factor, alive);
}

// Target for a new copy: a live node that does not hold the chunk yet. A node in a zone
// that has no live copy is preferred (to keep copies on different power lines); then the
// least-loaded node; then the lowest rank. Returns -1 if no node qualifies.
// `holders` should include targets of repairs that are already in flight.
inline int choose_repair_target(const std::vector<int>& holders,
                                const std::vector<NodeView>& nodes) {
  std::set<int> covered_zones;
  for (int h : holders) {
    const NodeView* n = find_node(nodes, h);
    if (n && n->alive) covered_zones.insert(n->zone);
  }
  const NodeView* best = nullptr;
  bool best_new_zone = false;
  for (const auto& n : nodes) {
    if (!n.alive) continue;
    if (std::find(holders.begin(), holders.end(), n.rank) != holders.end()) continue;
    bool new_zone = covered_zones.count(n.zone) == 0;
    bool better = !best || (new_zone && !best_new_zone) ||
                  (new_zone == best_new_zone &&
                   (n.load < best->load || (n.load == best->load && n.rank < best->rank)));
    if (better) {
      best = &n;
      best_new_zone = new_zone;
    }
  }
  return best ? best->rank : -1;
}

// Source of the copy: one of the live holders. `attempt` rotates through them, so a retry
// does not ask the same node again. Returns -1 if no holder is alive.
inline int choose_repair_source(const std::vector<int>& holders,
                                const std::vector<NodeView>& nodes, int attempt) {
  std::vector<int> live;
  for (int h : holders) {
    const NodeView* n = find_node(nodes, h);
    if (n && n->alive) live.push_back(h);
  }
  if (live.empty()) return -1;
  std::sort(live.begin(), live.end());
  return live[static_cast<std::size_t>(attempt) % live.size()];
}

struct RepairNeed {
  std::string hash;
  int live = 0;
};

// Chunks with the fewest live copies are repaired first.
inline void sort_repair_queue(std::vector<RepairNeed>& queue) {
  std::sort(queue.begin(), queue.end(), [](const RepairNeed& a, const RepairNeed& b) {
    return a.live != b.live ? a.live < b.live : a.hash < b.hash;
  });
}

}  // namespace shardvault
