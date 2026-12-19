// Load-shedding schedule: pure logic with explicit times (no MPI, no waiting).
#include <cstdio>
#include <filesystem>

#include "shardvault/schedule.hpp"

using namespace shardvault;
namespace fs = std::filesystem;

static int failures = 0;
static void expect(bool cond, const char* what) {
  std::printf("[%s] %s\n", cond ? " ok " : "FAIL", what);
  if (!cond) ++failures;
}

int main() {
  const double lead = 30;
  {
    Schedule s;
    int id = s.add(1, 100, 60);  // zone B off from t=100 to t=160
    expect(id == 1 && s.list().size() == 1, "add returns an id and the cut is listed");
    expect(s.zone_state(1, 0, lead) == ZoneState::kOn, "far before the cut: on");
    expect(s.zone_state(1, 69.9, lead) == ZoneState::kOn, "just before the lead window: on");
    expect(s.zone_state(1, 70, lead) == ZoneState::kLeaving, "at start - lead: leaving");
    expect(s.zone_state(1, 99.9, lead) == ZoneState::kLeaving, "just before the cut: leaving");
    expect(s.zone_state(1, 100, lead) == ZoneState::kOff, "at start: off");
    expect(s.zone_state(1, 159.9, lead) == ZoneState::kOff, "just before the end: off");
    expect(s.zone_state(1, 160, lead) == ZoneState::kOn, "at start + duration: on again");
    expect(s.zone_state(1, 500, lead) == ZoneState::kOn, "long after: on");
    expect(s.zone_state(0, 120, lead) == ZoneState::kOn && s.zone_state(2, 120, lead) == ZoneState::kOn,
           "other zones are not affected");
    expect(s.powered(1, 99.9) && !s.powered(1, 100) && !s.powered(1, 159.9) && s.powered(1, 160),
           "powered() is the physical state: off exactly on [start, end)");
    expect(s.zone_state(1, 95, 0) == ZoneState::kOn, "lead time 0: never leaving");
  }
  {
    Schedule s;  // two cuts on the same zone, and the lead window of the second inside the first
    s.add(2, 100, 20);   // C: 100..120
    s.add(2, 130, 10);   // C: 130..140, lead window 100..130
    expect(s.zone_state(2, 110, lead) == ZoneState::kOff, "off wins over leaving");
    expect(s.zone_state(2, 125, lead) == ZoneState::kLeaving, "between two cuts: leaving for the second");
    expect(s.zone_state(2, 135, lead) == ZoneState::kOff, "second cut: off");
    expect(s.zone_state(2, 140, lead) == ZoneState::kOn, "after both: on");
  }
  {
    Schedule s;  // two zones at once
    s.add(1, 100, 20);
    s.add(2, 100, 20);
    expect(s.zone_state(1, 105, lead) == ZoneState::kOff && s.zone_state(2, 105, lead) == ZoneState::kOff,
           "B and C off together");
    expect(s.zone_state(0, 105, lead) == ZoneState::kOn, "A stays on");
    expect(!s.has_total_blackout(3), "B and C only: zone A stays on, no total blackout");
    s.add(0, 110, 5);
    expect(s.has_total_blackout(3), "A added during the cut: all three off at t=110");
  }
  {
    Schedule s;
    expect(!s.next_event(0, lead).has_value(), "empty schedule: no next event");
    s.add(1, 100, 60);
    auto e = s.next_event(0, lead);
    expect(e && *e == 70, "next event before everything: start - lead");
    e = s.next_event(70, lead);
    expect(e && *e == 100, "after the lead event: the start");
    e = s.next_event(100, lead);
    expect(e && *e == 160, "after the start: the end");
    expect(!s.next_event(160, lead).has_value(), "after the end: nothing");
  }
  {
    Schedule s;
    int a = s.add(1, 100, 60), b = s.add(2, 200, 10);
    expect(s.remove(a) && s.list().size() == 1 && s.list()[0].id == b, "uncut removes one cut");
    expect(!s.remove(a), "removing an unknown id fails");
    int c = s.add(0, 0, 1);
    expect(c == 3, "ids are never reused");

    Schedule t;
    t.add(1, 100, 1000);
    expect(t.stop(1, 150) == 1 && t.powered(1, 150) && !t.powered(1, 149.9),
           "stop() ends a running cut now");
    expect(t.stop(1, 160) == 0, "stop() with no running cut does nothing");
    t.add(2, 100, 80);  // ends at 180
    t.prune(151);       // the stopped cut of zone B ended at 150
    expect(t.list().size() == 1 && t.list()[0].zone == 2, "prune forgets cuts that ended");
  }
  {
    fs::path dir = fs::temp_directory_path() / "shardvault_test_schedule";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const std::string path = (dir / "schedule.json").string();
    Schedule s;
    s.add(1, 1700000000.5, 60);
    s.add(2, 1700000100, 20);
    s.remove(1);
    expect(s.save(path), "save succeeds");
    Schedule r;
    expect(r.load(path), "load succeeds");
    expect(r.list().size() == 1 && r.list()[0].id == 2 && r.list()[0].zone == 2 &&
               r.list()[0].start == 1700000100 && r.list()[0].duration == 20,
           "the cuts survive saving and reloading");
    expect(r.add(0, 1, 1) == 3, "the id counter survives too");
    Schedule none;
    expect(!none.load((dir / "missing.json").string()) && none.list().empty(), "missing file: empty");
    {
      std::ofstream bad(dir / "bad.json");
      bad << "{not json";
    }
    expect(!none.load((dir / "bad.json").string()) && none.list().empty(), "damaged file: empty, no crash");
    fs::remove_all(dir);
  }

  std::printf(failures ? "%d test(s) FAILED\n" : "all tests passed\n", failures);
  return failures ? 1 : 0;
}
