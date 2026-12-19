// Repair planner decisions (no MPI).
#include <cstdio>

#include "shardvault/config.hpp"
#include "shardvault/repair_planner.hpp"

using namespace shardvault;

static int failures = 0;
static void expect(bool cond, const char* what) {
  std::printf("[%s] %s\n", cond ? " ok " : "FAIL", what);
  if (!cond) ++failures;
}

static std::vector<NodeView> cluster() {
  std::vector<NodeView> v;
  for (int r = 1; r <= 6; ++r) v.push_back({r, zone_of(r), true, 0});  // A A B B C C
  return v;
}
static void leave(std::vector<NodeView>& v, int rank) {
  for (auto& n : v)
    if (n.rank == rank) n.leaving = true;
}
static void kill(std::vector<NodeView>& v, int rank) {
  for (auto& n : v)
    if (n.rank == rank) n.alive = false;
}

int main() {
  {
    auto v = cluster();
    kill(v, 3);  // holders 1(A) 3(B) 5(C); node 3 died
    std::vector<int> holders = {1, 3, 5};
    expect(live_copies(holders, v) == 2, "live_copies ignores dead holders");
    expect(choose_repair_target(holders, v) == 4, "target: the other node of the lost zone (B)");
    int s0 = choose_repair_source(holders, v, 0), s1 = choose_repair_source(holders, v, 1);
    expect((s0 == 1 || s0 == 5) && (s1 == 1 || s1 == 5) && s0 != s1,
           "source: a live holder, rotates on retry");
  }
  {
    auto v = cluster();
    kill(v, 3);
    kill(v, 4);  // whole zone B is down
    std::vector<int> holders = {1, 3, 5};
    expect(choose_repair_target(holders, v) == 2, "no node in a new zone: same-zone node, lowest rank");
    v[5].load = 1;  // node 6 busier than node 2... (index 5 = rank 6)
    v[1].load = 9;  // node 2 very busy
    expect(choose_repair_target(holders, v) == 6, "least-loaded candidate wins");
  }
  {
    auto v = cluster();
    kill(v, 3);
    kill(v, 4);
    kill(v, 5);
    kill(v, 6);  // only zone A is alive
    std::vector<int> holders = {1, 3, 5};
    expect(desired_copies(v, kReplicationFactor) == 2, "desired copies shrinks to the live node count");
    expect(choose_repair_target(holders, v) == 2, "zone A: copy goes to node 2");
    expect(choose_repair_target({1, 2, 3}, v) == -1, "no candidate left: -1");
  }
  {
    auto v = cluster();
    std::vector<int> holders = {1, 3, 5};
    int t = choose_repair_target(holders, v);
    expect(t != 1 && t != 3 && t != 5 && t > 0, "never targets a node that already has the chunk");
    expect(choose_repair_target({1, 3, 5, 4}, v) == 2, "in-flight targets count as holders");
    auto dead = cluster();
    for (int r = 1; r <= 6; ++r) kill(dead, r);
    expect(choose_repair_source(holders, dead, 0) == -1, "no live holder: no source");
    expect(live_copies(holders, dead) == 0, "no live copies");
  }
  {
    std::vector<RepairNeed> q = {{"b", 2}, {"c", 1}, {"a", 2}, {"d", 1}};
    sort_repair_queue(q);
    expect(q[0].hash == "c" && q[1].hash == "d" && q[2].hash == "a" && q[3].hash == "b",
           "queue: fewest live copies first, then by hash");
  }

  // ---- Phase 3: leaving nodes
  {
    auto v = cluster();
    leave(v, 3);
    leave(v, 4);
    leave(v, 5);
    leave(v, 6);  // zones B and C are about to lose power
    std::vector<int> holders = {1, 3, 5};
    expect(live_copies(holders, v) == 1, "leaving holders do not count as copies");
    expect(up_copies(holders, v) == 3, "...but they are still up (they can answer reads)");
    expect(desired_copies(v, kReplicationFactor) == 2, "B and C leaving: desired = 2 (zone A only)");
    expect(choose_repair_target(holders, v) == 2, "the target is a staying node (zone A), never a leaving one");
    expect(choose_repair_target({1, 2, 3, 5}, v) == -1, "no staying node left without the chunk: -1");
    expect(choose_repair_source(holders, v, 0) == 1 && choose_repair_source(holders, v, 7) == 1,
           "source: the staying holder is preferred");
  }
  {
    auto v = cluster();
    leave(v, 3);
    leave(v, 4);
    leave(v, 5);
    leave(v, 6);
    std::vector<int> only_leaving = {3, 4, 5};
    expect(live_copies(only_leaving, v) == 0 && up_copies(only_leaving, v) == 3,
           "a chunk held only by leaving nodes has no counting copy");
    int s0 = choose_repair_source(only_leaving, v, 0), s1 = choose_repair_source(only_leaving, v, 1);
    expect(s0 > 0 && s1 > 0 && s0 != s1, "...but it still gets a source (a leaving holder), rotating");
    expect(choose_repair_target(only_leaving, v) == 1, "and its target is in zone A");
    kill(v, 3);
    kill(v, 4);
    kill(v, 5);
    expect(choose_repair_source(only_leaving, v, 0) == -1, "all holders dead: no source");
  }
  {
    auto v = cluster();
    leave(v, 5);
    leave(v, 6);  // only zone C leaves
    std::vector<int> holders = {1, 3, 5};
    expect(desired_copies(v, kReplicationFactor) == 3, "zone C leaving: 4 staying nodes, desired still 3");
    expect(choose_repair_target(holders, v) == 2,
           "no staying node in zone C, so no new zone: the lowest-rank staying node without the chunk");
  }
  // ---- trimming
  {
    auto v = cluster();
    expect(choose_trim_victim({1, 3, 5}, v, 3) == -1, "exactly desired copies: nothing to trim");
    expect(choose_trim_victim({1, 3}, v, 3) == -1, "fewer than desired: nothing to trim");
    int t = choose_trim_victim({1, 2, 3, 5}, v, 3);
    expect(t == 1 || t == 2, "4 copies: the victim is in the zone with two copies (A)");
    v[0].load = 10;  // node 1 is the busiest
    expect(choose_trim_victim({1, 2, 3, 5}, v, 3) == 1, "...the most loaded of them");
    v[0].load = 5;
    v[1].load = 5;
    expect(choose_trim_victim({1, 2, 3, 5}, v, 3) == 2, "equal load: the higher rank");
    int u = choose_trim_victim({1, 2, 3, 4, 5}, v, 3);
    expect(u >= 1 && u <= 4, "5 copies: never the only copy of zone C");
    expect(choose_trim_victim({1, 2, 3, 4, 5, 6}, v, 3) > 0, "6 copies: a victim exists");
    kill(v, 3);
    expect(choose_trim_victim({1, 2, 3, 5}, v, 3) == -1, "a dead holder does not count: 3 staying = desired");
    auto w = cluster();
    leave(w, 2);
    expect(choose_trim_victim({1, 2, 3, 5}, w, 3) == -1, "a leaving holder does not count either");
    auto z = cluster();
    kill(z, 3);
    kill(z, 4);
    kill(z, 5);
    kill(z, 6);  // only zone A: desired 2
    expect(choose_trim_victim({1, 2}, z, 2) == -1, "never below desired (2 in zone A)");
    expect(choose_trim_victim({1, 2, 3}, z, 2) == -1, "a dead copy next to 2 staying ones: keep both");
  }

  std::printf(failures ? "%d test(s) FAILED\n" : "all tests passed\n", failures);
  return failures ? 1 : 0;
}
