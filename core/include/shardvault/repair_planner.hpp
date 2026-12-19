// Pure decision functions for re-replication and trimming (no MPI, easy to unit-test).
//
// Three words are used everywhere (Phase 3):
//   up       the node can answer right now (alive, including nodes that are about to lose power)
//   staying  up AND not leaving: it will still be answering after the next power cut.
//            Only copies on staying nodes count, and only staying nodes receive new copies.
//   leaving  alive, but its zone loses power within the lead time (reads still work)
#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace shardvault {

struct NodeView {
  int rank = 0;
  int zone = 0;
  bool alive = false;
  uint64_t load = 0;     // chunk copies already stored (used to balance)
  bool leaving = false;  // its zone loses power soon (only set when the policy is on)
};

inline bool node_up(const NodeView& n) { return n.alive; }
inline bool node_staying(const NodeView& n) { return n.alive && !n.leaving; }

inline const NodeView* find_node(const std::vector<NodeView>& nodes, int rank) {
  for (const auto& n : nodes)
    if (n.rank == rank) return &n;
  return nullptr;
}

// Number of holders that can answer now (alive or leaving).
inline int up_copies(const std::vector<int>& holders, const std::vector<NodeView>& nodes) {
  int c = 0;
  for (int h : holders) {
    const NodeView* n = find_node(nodes, h);
    if (n && node_up(*n)) ++c;
  }
  return c;
}

// Number of holders that are staying: these are the copies that count.
inline int live_copies(const std::vector<int>& holders, const std::vector<NodeView>& nodes) {
  int c = 0;
  for (int h : holders) {
    const NodeView* n = find_node(nodes, h);
    if (n && node_staying(*n)) ++c;
  }
  return c;
}

inline int staying_nodes(const std::vector<NodeView>& nodes) {
  int c = 0;
  for (const auto& n : nodes) c += node_staying(n) ? 1 : 0;
  return c;
}

// How many staying copies a chunk should have: the replication factor, but never more
// than the number of staying nodes (otherwise it could never be reached).
inline int desired_copies(const std::vector<NodeView>& nodes, int replication_factor) {
  return std::min(replication_factor, staying_nodes(nodes));
}

// Target for a new copy: a staying node that does not hold the chunk yet. A node in a zone
// that has no staying copy is preferred (to keep copies on different power lines); then the
// least-loaded node; then the lowest rank. Returns -1 if no node qualifies.
// `holders` should include targets of repairs that are already in flight.
inline int choose_repair_target(const std::vector<int>& holders,
                                const std::vector<NodeView>& nodes) {
  std::set<int> covered_zones;
  for (int h : holders) {
    const NodeView* n = find_node(nodes, h);
    if (n && node_staying(*n)) covered_zones.insert(n->zone);
  }
  const NodeView* best = nullptr;
  bool best_new_zone = false;
  for (const auto& n : nodes) {
    if (!node_staying(n)) continue;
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

// Source of the copy: a staying holder if there is one, otherwise a leaving holder (which
// still answers; this saves a chunk whose copies are all in zones about to lose power).
// `attempt` rotates through the candidates, so a retry does not ask the same node again.
// Returns -1 if no holder is up.
inline int choose_repair_source(const std::vector<int>& holders,
                                const std::vector<NodeView>& nodes, int attempt) {
  std::vector<int> staying, leaving;
  for (int h : holders) {
    const NodeView* n = find_node(nodes, h);
    if (!n || !node_up(*n)) continue;
    (node_staying(*n) ? staying : leaving).push_back(h);
  }
  std::vector<int>& pick = staying.empty() ? leaving : staying;
  if (pick.empty()) return -1;
  std::sort(pick.begin(), pick.end());
  return pick[static_cast<std::size_t>(attempt) % pick.size()];
}

// Which copy to drop from a chunk that has more staying copies than `desired`.
// Rules: only staying holders are candidates; never go below `desired`; a node in a zone
// that holds more than one copy goes first (the last copy of a zone is kept as long as
// another choice exists); among those, the most loaded node, then the highest rank.
// Returns -1 if nothing should be dropped.
inline int choose_trim_victim(const std::vector<int>& holders, const std::vector<NodeView>& nodes,
                              int desired) {
  std::vector<const NodeView*> st;
  for (int h : holders) {
    const NodeView* n = find_node(nodes, h);
    if (n && node_staying(*n)) st.push_back(n);
  }
  if (static_cast<int>(st.size()) <= desired) return -1;
  std::map<int, int> per_zone;
  for (const NodeView* n : st) per_zone[n->zone]++;
  const NodeView* best = nullptr;
  bool best_dup = false;
  for (const NodeView* n : st) {
    const bool dup = per_zone[n->zone] > 1;
    const bool better = !best || (dup && !best_dup) ||
                        (dup == best_dup &&
                         (n->load > best->load || (n->load == best->load && n->rank > best->rank)));
    if (better) {
      best = n;
      best_dup = dup;
    }
  }
  return best ? best->rank : -1;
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
