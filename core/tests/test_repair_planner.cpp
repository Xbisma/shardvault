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

  std::printf(failures ? "%d test(s) FAILED\n" : "all tests passed\n", failures);
  return failures ? 1 : 0;
}
