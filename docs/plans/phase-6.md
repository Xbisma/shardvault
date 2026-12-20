# Phase 5b + Phase 6 plan: harden, re-run the experiments, then report, slides and demo

(When approved, this file is copied to `docs/plans/phase-6.md`.)

## Context
You asked me to review the whole code base and say whether the project is ready. Verdict: **the system is
feature-complete (Phases 0 to 5 all pushed, every automated check green), but not ready to write up.** The review
found four things that must be fixed first, because the report would otherwise contain wrong or unrepeatable numbers.
Phase 6 (report, slides, demo) comes after them.

## Review findings
| # | Finding | Evidence | Why it matters |
|---|---|---|---|
| 1 | **A real bug: an upload can abort because every node is declared DEAD at once.** E3, 3 nodes, 3 copies: runs 1 and 2 of 5 failed (`chunk 48 got 0 acks`, `chunk 70 got 1 acks`), E3 CSV has two rows of 0.0 MB/s and the mean (22.7 MB/s, "0.0 to 42.5") is wrong. | `experiments/logs/e3.log` lines 160-190: all three nodes `DEAD` at the same instant (17.42 s), "every chunk is back to 0 live copies", all `ALIVE again` 0.8 s later. Run 2 also took about 9 minutes. | A stalled but healthy cluster must not be treated as a dead one, and a failed upload must not leave data behind. Also a good finding for the report, if fixed. |
| 2 | **The aborted uploads left orphan chunk files** (disk_mb 191, 479 where it should be 0; later runs show 1248 MB instead of 768). | `e3.log` `RESULT` lines of runs 3 to 5 | The metadata never saw those chunks, so nothing ever deletes them: a disk leak. It also skewed the E3/E4 disk numbers. |
| 3 | **The committed results were measured on battery** (`env.txt`: "on battery; Balanced", commit `470122d (with uncommitted changes)`). E2 shows 2.9x on 8 threads (the Phase 1 smoke run showed 4.0x). | `experiments/env.txt`, `summary.md` | Not reproducible, throttled CPU. Re-run on AC power from a clean commit. |
| 4 | **`docs/` is git-ignored**, so the design, protocol, decisions, test notes and progress log are not on GitHub; 10 README links point to files that do not exist there. Team table still says `@...` and "Member 1/2/3". | `git ls-files docs` is empty; `docs/team.md` | Teammates and the instructor cannot see the documentation; the report is built from it. |

Checked and fine: no TODO/FIXME left in the code; all 6 unit tests, selftest, faulttest, cuttest comparison, bridge
end-to-end (7), backend (20) and frontend build/lint passed on the last full `test.ps1`; the docs hold no personal data
(searched for emails, user name, local paths).

**Not verified by me, and only you can do it:** the React dashboard has never been opened in a browser by me (no
browser tool). Please do the walk-through in "How you test it" below before the demo.

**Root cause of finding 1 is not proven yet.** Two explanations fit the log equally well, so the first step is to reproduce:
(a) the nodes were busy in synchronous chunk writes (each node writes, flushes and renames 32 chunks per batch in one
loop, and sends its heartbeat only between messages; Windows Defender real-time protection is on) and the heartbeats
were late; (b) the coordinator did not run `poll_events` for more than 3 s, so every node looked silent at the same
moment (the tracker only sees heartbeats, never acks or chunk data). The fixes below cover both.

Your decisions: **track `docs/`**; **fix the bug, then re-run**; deliverables are **a Word report and a PowerPoint deck**; **no template** from the instructor (standard structure, about 10 to 15 pages).

## Phase 5b: harden and re-measure (do first)

### 1. Reproduce and measure (no behaviour change yet)
- Add a stall detector to the coordinator: the longest gap between two `poll_events` calls, and per node the age of the
  last heartbeat at the moment it was declared dead. Printed in `cuttest`/`bench` `RESULT` lines and in the `node_dead` event detail.
- Reproduce with `mpiexec -n 4 ... --replicas 3 bench 256 5` (E3 3-node case) a few times, on AC power. The measurement
  decides which of (a) and (b) is the cause; the fix list below is then trimmed to what is needed.

### 2. Fixes (expected, confirmed or trimmed by step 1)
- **Any message from a node proves it is alive:** `wait_message`/`recv_message` for acks, chunk data and repair acks call
  `tracker_.heartbeat(rank, t)` too (not for nodes with simulated power-off; the existing guard for in-flight messages
  stays). Files: `core/src/coordinator.cpp` (`recv_message`, `poll_events`), `core/include/shardvault/health_tracker.hpp` unchanged API.
- **A blind coordinator must not blame the nodes:** if the time since the previous `poll_events` call is more than half the
  timeout (1.5 s), treat the gap as the coordinator's own stall: refresh every last-heard time to now before `tracker_.check`
  and log `coordinator_stall` with the length. A crashed node still dies 3 s after the stall ends, so `faulttest` timing is
  unchanged. New unit test in `core/tests/test_health_tracker.cpp` (fake clock: a 10 s gap does not kill anyone; a node
  silent for 3.1 s after the gap does die).
- **Heartbeat between chunk writes** in `storage_node.cpp` only if step 1 shows (a): check the heartbeat timer after each
  message (already the case) and cap messages handled per loop turn so a queue of 32 writes cannot starve it.
- **Clean up a failed upload:** when `put_file` aborts, send `DELETE` to every node that acknowledged a chunk of this
  upload that no committed file references (reuse the reference check of `delete_file`; the metadata was never changed, so
  this only removes strays). Also removes the disk leak of finding 2. `selftest` gains a check: an upload that fails
  halfway (the existing `before_batch_hook_` crashes the targets) leaves no chunk file on disk.
- Not changed: replication, repair and trimming algorithms, the protocol, the bridge.

### 3. Re-run the experiments and fix the harness
- `scripts/experiments.ps1`: refuse to run the full set on battery unless `-AllowBattery` is given (today it only warns,
  and the run was done on battery); refuse with uncommitted changes under `core/` unless `-AllowDirty`; stop the E3/E4
  series if a `bench` run fails instead of averaging a 0.0 row in; make `plot.py` skip failed runs (`ok=0`) and print a warning.
- Run the **full** suite on AC power (about 40 to 50 min), look at every plot, fill the Results table in `testing.md`.
- Expected honest findings to put in the report, not hide: E2 speedup is below the thread count because of memory
  bandwidth and hyper-threading (4 cores, 8 threads); E3 download does not scale with nodes on one laptop; 3 copies
  costs about 2.2x upload time (E4).

### 4. Repository hygiene
- `.gitignore`: remove `docs/` and `docs/plans/*.md`; keep `CLAUDE.md` ignored. Commit all of `docs/`.
- Fill `docs/team.md` (names and GitHub users): **I need these from you**; until then they stay as placeholders.
- Update `docs/progress-log.md`, `docs/decisions.md` (D-037 liveness by any message, D-038 stall guard, D-039 cleanup of a failed upload), `docs/protocol.md` (new event `coordinator_stall`).

## Phase 6: report, slides, demo
All under a new tracked folder `report/`. Numbers are never typed by hand: a script `report/make_tables.py` reads
`experiments/*/results.csv` and writes the tables and figure files the report and slides use, so the documents cannot
disagree with the data.

### 1. Report (`report/ShardVault_Report.docx`, about 12 to 15 pages, built with the docx skill)
Written for the course instructor and a technical reader who knows MPI and OpenMP.
1. Title page (project, course CS-426L, team, date), abstract (150 words).
2. Introduction: the load-shedding problem, objectives, what is new (**copy chunks before a scheduled outage**).
3. Background: which PDC concepts are used and where (MPI point-to-point and non-blocking sends, OpenMP parallel hashing,
   quorum W + R > N, heartbeats, content-addressed chunks).
4. System design: architecture diagram, node and zone layout, data model, placement, quorum read/write, failure detection,
   repair, the power simulator and policy split, trimming, the bridge and dashboard.
5. Implementation: components with sizes, threading rules (FUNNELED), testing (what each of the 6 unit tests and 5 MPI scenarios checks).
6. Experiments E1 to E5: setup, method, tables, figures, discussion, threats to validity (one laptop, simulated power and crash, 5 runs).
7. Limitations and future work: single coordinator (no election), metadata in one JSON file, no garbage collection of stray files from nodes that were down, bridge without authentication, real schedule download, multi-machine MPI.
8. Conclusion; references (Dynamo, Raft/Paxos for contrast, MPI standard, OpenMP spec, MS-MPI); appendix: how to run, command list, team contributions.
- Figures: the 6 experiment PNGs, plus 3 diagrams made by `report/make_figures.py` (architecture, upload/quorum sequence, blackout timeline with and without pre-copy). Dashboard screenshots: **you take them** (list in the final message), I insert them.

### 2. Slides (`report/ShardVault_Slides.pptx`, 12 to 14 slides, built with the pptx skill)
Problem, idea, architecture, PDC concepts map, data path (upload/quorum), failure handling, the power-cut feature,
live demo slide, E1 result (the headline), E2 and E3/E4/E5 in one slide each, limitations, conclusion, Q and A. Speaker notes on each slide.

### 3. Demo (`docs/demo-script.md`, 6 minutes, with timings)
Reuses `scripts/start_dashboard.ps1`: upload a file, crash a node, schedule a 20 s cut of B and C with pre-copy OFF and
then ON, delete. Includes a pre-flight checklist (AC power, ports free, 200 MB test file ready), what to say at each step,
what to do if something breaks (restart commands, `demo_blackout.ps1` as the text-mode fallback), and "record a backup video" as a step for you.

## Files
| Area | Files |
|---|---|
| Core fixes | `core/src/coordinator.cpp`, `core/include/shardvault/coordinator.hpp`, `core/src/storage_node.cpp`, `core/tests/test_health_tracker.cpp` |
| Harness | `scripts/experiments.ps1`, `experiments/plot.py`, `scripts/test.ps1` (adds the new checks) |
| Results | `experiments/e1..e5/*`, `summary.md`, `env.txt` (regenerated) |
| Repo | `.gitignore`, `docs/**` (now tracked), `README.md` |
| Phase 6 | `report/make_tables.py`, `report/make_figures.py`, `report/figures/*`, `report/ShardVault_Report.docx`, `report/ShardVault_Slides.pptx`, `docs/demo-script.md` |

## Verification
1. Reproduction run before the fix shows the failure or the stall number; after the fix the same 3-node, 256 MB, 5-run
   `bench` passes 10 out of 10 times, with disk use exactly `N x 256` MB after each run and 0 MB after a failed upload.
2. Full `test.ps1` passes (including the new unit test and the failed-upload check); `faulttest` detection time is still 2 to 4.5 s.
3. Full `experiments.ps1` on AC power ends with `EXPERIMENTS PASSED` and no `ok=0` rows; `env.txt` says "on AC power" and a clean commit.
4. Report and slides: converted to PDF and every page looked at (no overflowing tables, figures sharp, page count in range);
   a script checks that every number in the report tables equals `summary.md`; the file opens in Word.
5. Demo: I run the demo script start to finish on the real stack and time it (6 min +- 1).
6. The git steps are handed to you (branches `fix/core-liveness-stall-guard`, `docs/track-docs`, `docs/phase6-report`),
   with exact files, messages and commands. You run git.

## Order of work (checkpoints)
1. Stall detector + reproduction. **Checkpoint: cause identified, you see the numbers.**
2. Fixes + unit test + selftest check. **Checkpoint: full `test.ps1` green; E3 3-node case passes 10/10.**
3. Harness changes, then the full experiment run on AC power. **Checkpoint: you plug in the laptop; I review all plots with you.**
4. Docs tracked, team table, results table, progress log. **Checkpoint: README links all work.**
5. Figures and tables script, report, slides, demo script. **Checkpoint: draft report and slides for your review before polishing.**

## Risks
| Risk | How it is handled |
|---|---|
| The fix changes failure-detection timing | the stall guard only acts after a gap above 1.5 s; `faulttest` and the unit test pin the 2 to 4.5 s window |
| The stall is Windows Defender / disk and cannot be fixed in code | then it is documented as a measured limitation, the stall guard still prevents the false DEAD, and the report says what the exclusion list would change |
| E3 results change after the fix | that is fine: the report uses the new numbers; the old run is described as the bug that was found |
| I invent report facts | numbers come from CSVs by script; design statements from the code and decisions; anything I cannot verify is marked for you |
| Team names, course details, screenshots missing | listed explicitly at the end; placeholders are visible, never invented |

## Out of scope
New features, a different consensus protocol or coordinator election, multi-machine runs, real load-shedding schedule
download, and writing anything for you to submit under your name beyond the editable drafts.
