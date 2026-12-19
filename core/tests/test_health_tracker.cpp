// HealthTracker with a fake clock: no MPI and no real waiting.
#include <cstdio>

#include "shardvault/health_tracker.hpp"

using shardvault::HealthTracker;

static int failures = 0;
static void expect(bool cond, const char* what) {
  std::printf("[%s] %s\n", cond ? " ok " : "FAIL", what);
  if (!cond) ++failures;
}

int main() {
  HealthTracker t(4, 3.0);  // ranks 1..3
  t.start(0.0);
  expect(t.alive(1) && t.alive(2) && t.alive(3), "all nodes start alive");
  expect(!t.alive(0) && !t.alive(4) && !t.alive(-1), "invalid ranks are never alive");

  t.heartbeat(1, 1.0);
  t.heartbeat(2, 1.0);
  t.heartbeat(3, 1.0);
  t.heartbeat(1, 2.0);
  t.heartbeat(2, 2.0);  // node 3's last heartbeat stays at t=1.0

  expect(t.check(3.9).empty(), "silent for 2.9 s: still alive");
  expect(t.check(4.0).empty(), "silent for exactly 3.0 s: still alive (timeout is 'more than')");
  auto died = t.check(4.1);
  expect(died.size() == 1 && died[0] == 3, "silent for 3.1 s: node 3 declared dead");
  expect(!t.alive(3), "node 3 is dead");
  expect(t.check(4.2).empty(), "a dead node is reported only once");

  expect(t.heartbeat(3, 5.0), "heartbeat from a dead node reports a revival");
  expect(t.alive(3), "node 3 alive again");
  expect(!t.heartbeat(3, 5.5), "ordinary heartbeat is not a revival");

  auto both = t.check(5.2);  // node 1 and 2 last seen at 2.0 -> 3.2 s of silence
  expect(both.size() == 2 && both[0] == 1 && both[1] == 2, "several nodes can die in one check");
  expect(t.age(3, 6.0) > 0.4 && t.age(3, 6.0) < 0.6, "age is measured from the last heartbeat");

  {  // planned power-off
    HealthTracker p(3, 3.0);
    p.start(0.0);
    expect(p.set_dead(1) && !p.alive(1), "set_dead marks a live node dead");
    expect(!p.set_dead(1), "set_dead on a dead node reports false (dead only once)");
    expect(p.check(100.0).size() == 1 && p.check(100.1).empty(),
           "check() does not report a node that set_dead already marked");
    expect(!p.set_dead(0) && !p.set_dead(7), "set_dead ignores invalid ranks");
    p.start(200.0);
    p.set_dead(2);
    expect(p.heartbeat(2, 201.0) && p.alive(2), "a later heartbeat revives it");
  }

  std::printf(failures ? "%d test(s) FAILED\n" : "all tests passed\n", failures);
  return failures ? 1 : 0;
}
