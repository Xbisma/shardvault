# Phase 3 Plan: power zones, load-shedding schedule, copy before the cut

Status: **implemented** (2026-12-20). Differences from this plan are listed in `docs/progress-log.md` and decisions D-020 to D-026.

## Goal
This is the new idea of the project. The administrator enters the load-shedding schedule. Before a
zone loses power, the coordinator copies that zone's chunks to nodes that stay on, so that no chunk is
ever down to one copy, no read times out, and no repair has to start after the lights go out.
When the power returns, the extra copies are trimmed.

Phase 3 also builds the **fair comparison** that experiment E1 needs: the same blackout with the
feature off (Phase 2 behaviour, repair after the cut) and on, measured the same way.

## What you will be able to do afterwards
```
sv> put big.bin
sv> lead 10                  # start copying 10 s before a cut (default 30 s)
sv> cut B in 15 for 20       # zone B loses power in 15 s, for 20 s
sv> cut C in 15 for 20       # zone C too
sv> cuts                     # the schedule, with countdowns
sv> nodes                    # B and C show LEAVING, then OFF, then ALIVE again
sv> health                   # copies that will stay on, bytes pre-copied, protection status
sv> precopy off              # same blackout again, but the coordinator ignores the schedule
```
What you see with the feature **on**: 10 s before the cut the nodes of B and C turn `LEAVING` and chunks
are copied into zone A; at the cut they turn `OFF`, every read still works with no timeouts; when the
power returns they turn `ALIVE` and the extra copies are removed. With the feature **off**: the nodes
simply go silent, they are declared `DEAD` 3 s later, reads time out or are served from one copy, and
repair only starts then.

## Design

### 1. Two separate things: the physical power cut and the coordinator's policy
This separation is what makes experiment E1 fair.
- **Power simulator (the "world").** Executes the schedule on the nodes at the right time: sends the
  existing `CONTROL` crash/restore messages to every node of the zone (a power cut is a crash that
  was scheduled; no new node-side behaviour). It always runs, whatever the policy is.
- **Policy (the coordinator's "brain").** With `precopy on` it also reads the schedule to prepare. With
  `precopy off` it is blind to the schedule and finds out only through missing heartbeats, exactly
  as in Phase 2.

### 2. Node states
| State | Meaning | Counts as a copy for the future | Can serve reads now |
|---|---|---|---|
| ALIVE | heartbeats arrive | yes | yes |
| LEAVING | its zone loses power within the lead time (policy on) | **no** | yes |
| OFF | its zone is without power (policy on: known at once, no 3 s wait) | no | no |
| DEAD | silent for more than 3 s (a crash, or a cut seen by the failure detector) | no | no |

### 3. One definition of "usable", used everywhere
Today `tracker_.alive(r)` is checked in about 13 places (placement, reads, repair, metrics, tests).
I replace them with three small functions so the rules cannot drift apart:
- `up(r)`: the node can answer now (alive, or leaving).
- `staying(r)`: it can answer now and will keep answering (alive and not leaving). Copies on staying
  nodes are the ones that count. **Writes target only staying nodes. Repair targets are staying nodes.**
- Reads prefer staying nodes but may use leaving ones.

`NodeView` gets a `leaving` flag. `live_copies`, `desired_copies` and `choose_repair_target` use
`staying`. `choose_repair_source` prefers a staying holder but accepts a leaving one, which is what
saves a chunk whose copies are all in the zones that are about to go dark.

### 4. The schedule
- `PowerCut { id, zone, start, duration }`, in a small `Schedule` class (pure logic, takes the time as a
  parameter so it can be unit-tested): `add`, `remove`, `list`, `zone_state(zone, now, lead)` returning
  on / leaving / off, and `next_event(now)`.
- Times are stored as wall-clock seconds in `<data-dir>/schedule.json`, so the schedule survives a
  restart: if you restart during a cut, the zone is still off.
- Shell: `cut <A|B|C> in <seconds> for <seconds>`, `cut <A|B|C> at HH:MM for <seconds>`, `cuts`,
  `uncut <id>`, `lead <seconds>`, `precopy on|off`, `power <A|B|C> off|on` (immediate manual cut, for
  quick tests).
- Cuts are real physical events, so they are never rejected. If the schedule leaves **no** zone
  powered at some moment, the command prints a warning (the documented limit: one zone must stay on).

### 5. Pre-emptive replication (policy on)
- At `start - lead` the zone's nodes become `LEAVING`. The **existing repair engine** does the work with
  the new definitions: every chunk must have `min(3, staying nodes)` copies on staying nodes. With B and C
  both leaving, that means 2 copies, in zone A's two nodes. Fewest-copies-first, 4 at a time, node to node.
- At `start` the simulator switches the nodes off and the coordinator marks them `OFF` immediately
  (`HealthTracker::set_dead`), so there is no detection delay and no `node_dead` noise.
- At `start + duration` the simulator restores the nodes; they send a heartbeat and become `ALIVE`.
- Protection report: when every chunk has its staying copies the coordinator logs `protected` with the
  time it took. If the cut starts before that, it logs how many chunks were still unprotected, so a
  too-short lead time is visible instead of silent.
- A node that crashes during the lead window is handled by the normal Phase 2 logic.

### 6. Trimming the extra copies (the open item from Phase 2, D-017)
After the power returns, chunks can have more than 3 copies (the pre-copies plus the returning ones).
- Wait for a quiet period (`kTrimGraceSec = 10`): no node state change, no repair in flight, no cut
  in its lead window.
- For a chunk with more than 3 **staying** copies, choose the copy to drop: a node in a zone that has
  more than one copy, the most loaded first; never drop the last copy of a zone while another
  choice exists. Never trim if it would leave fewer than 3 (or `desired`) staying copies.
- Remove the node from the metadata first, then send it a new `DELETE` message (tag 5, header only, the
  node deletes the file, no reply). A lost message only leaves a harmless stray file.
- Messages from the coordinator to one node arrive in order, so a `DELETE` followed by a new
  `PUT_CHUNK` of the same chunk cannot be reordered.

### 7. Metrics, measured against the real state of the nodes
Phase 2 counted "live copies" from the coordinator's *belief* (the failure detector). That would hide
the 3 s the blind coordinator spends not knowing. For E1 the metrics use the **physical truth** kept by
the simulator (`powered(r)`), the same in both modes:
- **at-risk chunk-seconds:** total time chunks spent with fewer than 2 powered copies (the headline
  number for E1), and **unavailable chunk-seconds** (0 powered copies; should be 0).
- **read quality:** a background probe reads a small file once per second during the experiment and
  records ok / read from a single copy (*degraded*) / timeouts / failed, and the latency.
- **cost:** bytes copied before the cut, number of extra copies, copies trimmed afterwards.
- New events in `events.csv`: `cut_scheduled`, `node_leaving`, `power_off`, `power_on`, `protected`,
  `unprotected_at_cut`, `trim`, `trim_done`.

### 8. Automated comparison: `cuttest`
`cuttest <on|off> [MB]` runs one blackout and prints one `RESULT ...` line with the numbers.
`scripts\cuttest.ps1` runs both modes on fresh data folders and compares them.

Scenario (defaults for the test; the final E1 in Phase 5 uses 256 MB, a 60 s cut and a 30 s lead):
48 MB file plus a 4 MB probe file; zones B and C cut together for 10 s, starting 10 s after the
setup, lead time 6 s; probe reads every second from before the cut until 8 s after it.

Checks in each run:
- the schedule is executed (nodes go off and come back at the right times);
- every chunk stays readable during the cut, and the downloaded file is byte-identical afterwards;
- after the power returns and the quiet period, every chunk is back to exactly 3 copies in 3 zones
  (trimming works).

Checks in the comparison (`cuttest.ps1`):
- **on:** at-risk chunk-seconds close to 0, no failed reads, no probe timeouts, no degraded reads;
- **off:** at-risk chunk-seconds clearly greater (expected at least 3 s times the number of chunks), and
  timeouts or degraded reads appear;
- on is better than off on every one of these numbers.

## Files
| File | Change |
|---|---|
| `core/include/shardvault/schedule.hpp` (new) | `PowerCut`, `Schedule` (pure logic, time as a parameter) |
| `core/include/shardvault/repair_planner.hpp` | `leaving` flag; `staying`-based counts and targets; source preference; `choose_trim_victim` |
| `core/include/shardvault/health_tracker.hpp` | `set_dead(rank)` for planned power-off |
| `core/include/shardvault/chunk_store.hpp` | `remove(hash)` |
| `core/include/shardvault/protocol.hpp`, `config.hpp` | tag `DELETE` = 5; `kTrimGraceSec` |
| `core/src/storage_node.cpp` | `DELETE` handler |
| `core/src/coordinator.cpp` (+ `.hpp`) | power simulator, policy (leaving/off), `up`/`staying`/`powered`, trimming engine, ground-truth metrics, read probe, new commands, `cuttest` |
| `core/tests/test_schedule.cpp` (new), `test_repair_planner.cpp`, `test_health_tracker.cpp`, `test_chunk_store.cpp` | unit tests |
| `scripts/cuttest.ps1`, `scripts/demo_blackout.ps1` (new), `scripts/test.ps1` | comparison runner, guided demo, run everything (with a `-Quick` switch that skips the long MPI scenarios) |
| `docs/` | protocol, architecture, decisions D-020+, testing, progress log, demo guide, team phase table |

## Tests
**Unit tests (no MPI):**
- Schedule: a zone is on before `start - lead`, leaving from `start - lead` to `start`, off from `start` to
  `start + duration`, on again after; two cuts on the same zone; two zones at once; `next_event`;
  `uncut`; saving and reloading.
- Planner: leaving nodes are never a repair target and do not count as copies; a chunk held only by
  leaving nodes still gets a source; B and C leaving gives desired = 2 in zone A; trim picks the right
  victim (duplicate zone first, never below `desired`, never the last copy of a zone).
- `set_dead` marks a node dead once and a later heartbeat revives it; chunk store `remove`.

**MPI scenarios:** the existing `selftest` and `faulttest` must still pass unchanged, plus `cuttest on`
and `cuttest off` and their comparison.

## Order of work (checkpoints)
1. Pure logic with unit tests: `Schedule`, planner changes, `set_dead`, `choose_trim_victim`, `ChunkStore::remove`.
   **Checkpoint: ctest green.**
2. Node `DELETE` handler.
3. Coordinator: physical-state tracking, power simulator, `schedule.json`, the new commands, and the
   LEAVING/OFF display in `nodes`. Replace the scattered `tracker_.alive` checks with `up`/`staying`/`powered`.
   **Checkpoint: Phase 1 selftest and Phase 2 faulttest still pass. You can schedule a cut and watch
   the states change.**
4. Pre-emptive policy: leaving, planned off, `protected` reporting.
   **Checkpoint: with `precopy on` a cut causes no `node_dead` and no timeouts.**
5. Trimming engine. **Checkpoint: after the cut the chunks return to 3 copies.**
6. Ground-truth metrics, read probe, new events.
7. `cuttest`, `cuttest.ps1`, `demo_blackout.ps1`, update `test.ps1`.
8. Documentation, then the review and git steps, as in the earlier phases.

## Risks
| Risk | How it is handled |
|---|---|
| The pre-copy does not finish within the lead time (big data, short lead) | `protected` / `unprotected_at_cut` events show it; the test uses a lead time that is long enough, and I will measure the copy rate (the 256 MB case needs 256 chunk copies in under 30 s) |
| Metrics that use the coordinator's belief hide the blind period | metrics use the simulator's physical truth in both modes |
| Replacing about 13 liveness checks could break Phase 1 and 2 behaviour | done in one step with a checkpoint that re-runs `selftest` and `faulttest` |
| Trimming deletes a copy that is needed | metadata is updated first, never goes below the target, quiet period before trimming, unit-tested victim choice |
| Time-based tests are slow or flaky on a loaded laptop | the comparison uses wide margins (copies needed in the lead time have several seconds to spare), and `test.ps1 -Quick` skips the long scenarios |
| A restart during a cut | the schedule is stored in wall-clock time, so the simulator re-applies a running cut at start-up |

## Decisions I will record (tell me if you disagree with any)
- A power cut is a scheduled crash on the node side; the simulator is separate from the policy so that
  "feature off" is a fair baseline.
- Times: `in <seconds>` for demos and tests, `at HH:MM` for real schedules; durations in seconds.
- Default lead time 30 s, as in your project idea; the tests use shorter times.
- LEAVING nodes keep serving reads but receive no new writes and do not count as copies.
- Cuts are never rejected; a schedule that leaves no zone on only produces a warning.
- Extra copies are trimmed after a 10 s quiet period, using a new `DELETE` message.
- Metrics use the physical state of the simulated nodes.

## Out of scope for this phase
Downloading the schedule from IESCO/LESCO (the schedule stays typed in), a user-facing `rm` command and
garbage collection of old chunks, the dashboard and the TCP bridge (Phase 4), the final repeated E1
run at 256 MB / 60 s with CSV and plots (Phase 5), electing a new coordinator.
