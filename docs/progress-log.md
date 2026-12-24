# Progress Log

One entry per working session, newest at the bottom. Template:

```
## YYYY-MM-DD: <short title>
**Who:**
**Done:**
**Problems:**
**Next:**
```

---

## 2026-12-20: Phase 0: environment, skeleton, docs, repo
**Who:** project setup (with Claude Code)
**Done:**
- Chose the stack: C++17 + MS-MPI + OpenMP (MSYS2 g++), FastAPI, React + Vite. See `decisions.md` D-001 to D-007.
- Installed Microsoft MPI 10.1, MSYS2 (g++ 16.2, CMake 4.5, Ninja, msmpi, libgomp, gdb) and the GitHub CLI. Added MSYS2 to PATH.
- Created the repo layout (`core/`, `dashboard/`, `docs/`, `scripts/`, `experiments/`), `.vscode` tasks and recommended extensions, and GitHub PR/issue templates.
- Hello-world `core/src/main.cpp`: `mpiexec -n 7` prints the coordinator and 6 nodes with zones A/B/C; OpenMP reports 8 threads.
- Backend: FastAPI `/health` and a pytest test that passes. Frontend: Vite React TS placeholder that calls `/health`.
- Vendored `nlohmann/json` v3.12.0.
- Docs: setup, architecture, protocol (draft), decisions, testing plan, team.

**Problems:**
- CMake could not find OpenMP (`cannot find -lgomp`). In MSYS2 the OpenMP runtime is a separate package, `mingw-w64-ucrt-x86_64-libgomp`. Installing it fixed the error, and it is now in `setup.md`.

**Next:**
- Teammates: follow `docs/setup.md` and accept the GitHub invite.
- Fill in names in `team.md`.
- Plan Phase 1: chunking, SHA-256 with OpenMP, PUT/GET with 3 replicas and quorum.

## 2026-12-20: Phase 1: chunking, replication, quorum, integrity
**Who:** Claude Code, with the project owner reviewing.
**Done:**
- `sha256.hpp`: header-only SHA-256, verified with FIPS known-answer vectors.
- `chunk_store.hpp`: on-disk chunk files, atomic writes (temp file + rename).
- `protocol.hpp`: MPI tags and the 80-byte message header.
- `storage_node.cpp`: node loop (PUT/GET/shutdown), re-verifies hashes before storing.
- `coordinator.cpp`: metadata (persisted to `metadata.json`), zone-aware placement, batched upload with OpenMP hashing and W=2 quorum, batched download with R=2 reads, SHA-256 verification of every copy and fallback to the third replica, command shell, selftest.
- `scripts/test.ps1` runs all checks; `scripts/run_cluster.ps1` now forwards arguments.
- Docs: protocol (real layout), decisions D-008 to D-011, testing (unit tests and first measurements).

**Results:**
- `ctest`: 2/2 pass. `selftest` passes with 7, 4 and 2 processes, and for 16 MB and 256 MB.
- A deliberately damaged replica is detected by its hash and the download is still byte-identical.
- Data and metadata survive restarting `mpiexec`.
- OpenMP hashing speedup on 8 threads: about 4.0x (smoke test, see `testing.md`).

**Problems:**
- The `selftest` corruption check failed with a single storage node, because there is no second copy. That was a mistake in the test, not in the system; the check now runs only when a chunk has 2 or more replicas.

**Not done / next:**
- No delete command and no garbage collection of old chunks (decision D-008).
- Phase 2: heartbeats, 3 s failure detection, automatic re-replication; add timeouts so a dead node cannot block an upload (D-009).

## 2026-12-20: Phase 2: heartbeats, failure detection, automatic repair
**Who:** Claude Code, with the project owner reviewing. Plan: `docs/plans/phase-2.md`.
**Done:**
- New: `health_tracker.hpp` (heartbeat bookkeeping with an injectable clock), `repair_planner.hpp` (pure repair decisions), unit tests for both (4 ctest tests in total).
- Storage node: heartbeats, simulated crash/restore, `REPLICATE` and `REPLICA_PUSH` handling, all sends non-blocking.
- Coordinator: event loop with a stdin reader thread, failure detector, request timeouts with global request ids, live-only placement and reads, repair engine, metrics (chunk-seconds below 3 and 2 live copies), `events.csv`.
- Shell: `crash`, `restore`, `nodes`, `health`, `wait`, `faulttest`, and `--script <file>`. `scripts/demo_failure.ps1` for a guided demo; `scripts/test.ps1` now also runs `faulttest`.
- Metadata format 2 (global chunk table); Phase 1 metadata is converted on read.
- Docs: protocol, architecture, decisions D-012 to D-019, testing, README, demo guide.

**Results:** all checks pass (`scripts\test.ps1`). `faulttest` passed in every run after the last change (3 consecutive runs, plus the full `test.ps1`). Detection takes about 3 s after the last heartbeat; repairs finish within about 0.5 s of detection; 256 MB throughput unchanged (93 MB/s up, 200 MB/s down).

**Problems found and fixed during the work:**
- 256 MB downloads dropped to 33 MB/s: nodes slept between polls while a non-blocking send was in flight, and such a send only advances while the node calls MPI. Fixed (D-019).
- Repairs timed out after 5 s when nodes that crashed together were detected up to 1 s apart, so a repair used a node that had crashed but was not yet declared dead. Fixed by cancelling repairs that involve a node at the moment it is declared dead (D-015).

**Differences from the plan:** the heartbeat has no chunk count (D-013); added `--script`, `demo_failure.ps1`, the repair-source rotation, extra-node placement (D-016) and metadata format 2 (D-014), all needed to make the scenarios work or demonstrable.

**Not done / next:**
- No trimming of extra copies after a node comes back (planned for Phase 3, D-017). No delete command.
- Phase 3: power zones, the load-shedding schedule, and copying chunks before a scheduled cut, then comparing with the reactive repair measured here.

## 2026-12-20: Phase 3: power zones, load-shedding schedule, copy before the cut
**Who:** Claude Code, with the project owner reviewing. Plan: `docs/plans/phase-3.md`.
**Done:**
- New: `schedule.hpp` (pure schedule logic with the time as a parameter, saved to `schedule.json`), `test_schedule.cpp`. Extended: `repair_planner.hpp` (`leaving` flag, staying-based counts and targets, source preference, `choose_trim_victim`), `HealthTracker::set_dead`, `ChunkStore::remove`, tag `DELETE` = 5, `kTrimGraceSec`.
- Storage node: `DELETE` handler (no new power behaviour: a cut is the existing crash/restore).
- Coordinator: power simulator (world) separate from the policy (`precopy on|off`), node states ALIVE / LEAVING / OFF / DEAD, `up` / `staying` / `powered` replacing the scattered liveness checks, pre-emptive replication with the existing repair engine, `protected` / `unprotected_at_cut` reporting, trimming engine, metrics on the physical state, new commands (`cut`, `cuts`, `uncut`, `lead`, `precopy`, `power`, `cuttest`).
- `cuttest <on|off> [MB]` (one blackout, one `RESULT` line, 11 checks including the read probe), `scripts/cuttest.ps1` (both modes on fresh folders, compared), `scripts/demo_blackout.ps1`, `scripts/test.ps1 -Quick`.
- Docs: protocol, architecture, decisions D-020 to D-026, testing, demo guide, README, team phase table.

**Results:** the complete `scripts\test.ps1` passes: 5/5 unit tests, `selftest`, `faulttest` (unchanged, still 21 checks), `cuttest` off and on, and the comparison. Blackout of B and C for 10 s (54 chunks): with pre-copy off 139 to 146 at-risk chunk-seconds, 1 to 2 probe reads with timeouts (max latency about 2 s); with pre-copy on 0 at-risk chunk-seconds, 28 of 28 probe reads ok (max 70 ms), all chunks protected 0.5 s after the lead window started (54 copies, 52 MB). Trimming returned every chunk to exactly 3 copies in 3 zones, also on disk, about 10 s after the power returned. A restart during a cut re-applies it.

**Differences from the plan:**
- The comparison expects at least 2 s times the number of chunks of at-risk time with the feature off, not 3 s: detection takes 3 s after the node's last heartbeat, which was up to 1 s before the cut (measured about 2.6 s per chunk). D-026.
- A repair is started right after another finishes, not only every 50 ms (the copy rate matters near a cut). D-025.
- A heartbeat from a node in a dark zone is dropped (it was in flight when the power went). D-024.
- Added `uncut`'s effect on a running cut (power returns at once) and the fallback to nodes that are up when none stays on (D-021).

**Not done / next:**
- The final E1 at 256 MB / 60 s / 30 s lead with repeated runs, CSV and plots is Phase 5. The copy rate was measured only at 54 chunks (about 0.5 s); the 256-chunk case still has to be measured there.
- No user-facing delete or garbage collection; no schedule download; Phase 4: TCP bridge, FastAPI, dashboard (it needs `cut`, `cuts`, `uncut`, `precopy`, `lead` and the node states).


## 2026-12-20: Phase 4: TCP bridge, FastAPI API, React dashboard, file delete
**Who:** Claude Code, with the project owner reviewing. Plan: `docs/plans/phase-4.md`.
**Done:**
- New C++: `bridge.hpp` / `bridge.cpp` (Winsock server on 127.0.0.1, newline-delimited JSON, accept thread + one reader thread per connection, request queue, `reply()`), `test_bridge.cpp` (6th unit test). Threads never call MPI.
- Coordinator: `--bridge [port]`; `handle_request` for the operations in `protocol.md` section 2; quick operations are answered inside `poll_events` (so also during a long upload), heavy ones (put, get, delete, shutdown) one at a time from the main loop; `nodes_json`, `zones_json`, `cuts_json`, `health_json`, `files_json`, `events_json` next to the `print_*` functions; an in-memory ring of the last 500 events; `errorf` keeps the reason of a failed put/get/delete for the reply.
- File delete: `delete_file` and the shell command `rm` (reference counting across files, metadata first, `DELETE` to holders that are up); five new checks in `selftest`.
- FastAPI: `bridge.py` (asyncio client, request ids, reader task, reconnect, 1 s fail-fast after a refused connect), `config.py`, `models.py` (input validation), `main.py` with the endpoints of `protocol.md` section 3; uploads streamed to disk, files passed by path.
- React dashboard (plain CSS + SVG, no new dependencies): connection banner, pre-copy switch and lead time, zone grid with node cards (Crash / Restore, per-zone Cut / Restore power), schedule form and list with countdowns, files panel with upload progress, health panel, stacked "copies over time" chart, event feed, error toasts. Vite proxy `/api` to port 8000.
- Scripts: `start_dashboard.ps1` (three windows and the browser), `bridgetest.ps1` (real cluster + FastAPI end to end); `test.ps1` also runs the bridge test, `npm run build` and `npm run lint`.
- Docs: protocol (bridge operations, REST table), architecture (bridge sequence diagram), decisions D-027 to D-032, testing, setup, demo guide section 7, README, team phase table.

**Results:** `scripts\test.ps1` passes (6 of 6 unit tests, `selftest` with the new delete checks, `faulttest` unchanged, bridge end-to-end 7 of 7, `cuttest` off and on with the comparison, 20 backend tests, frontend build and lint). Bridge end-to-end: snapshots answered in under 1 s during a 96 MB upload; a planned cut shows node 3 going LEAVING, OFF, ALIVE with a `protected` event and no `node_dead`; delete frees every chunk file on disk; `shutdown` exits with code 0. The `cuttest` numbers are the same as in Phase 3 (at-risk 160 chunk-seconds off, 0 on).

**Problems found and fixed during the work:**
- `__attribute__((format(printf)))` on `errorf` does not know `%zu` under MinGW; it uses `gnu_printf`.
- A refused connection takes about 2 s on Windows, which made every dashboard poll wait while the coordinator is down; the API client now fails fast for 1 s after a failed connect (D-031).
- `Start-Process -PassThru` returned an empty `ExitCode` in `bridgetest.ps1` until the process handle was read once.
- `npm` writes its "notice" lines to stderr; with `$ErrorActionPreference = 'Stop'` `test.ps1` treated them as errors, so it runs npm through `cmd /c`.

**Differences from the plan:**
- The `cut_remove` argument is `cut_id` (`id` is the request id). Error replies also carry `code` (`bad_request` or `not_found`), which FastAPI maps to 400 / 404.
- `shutdown` is a heavy operation (it waits for a running upload to finish).

**Not verified:** the dashboard was built, linted and exercised through the Vite proxy (upload, download, delete, cuts, validation errors), but I could not open it in a browser in this session. Please look at it once with `scripts\start_dashboard.ps1` and the walk-through in `demo.md` section 7 (layout, colours, countdowns, the chart).

**Not done / next:**
- Phase 5: the experiments E1 to E5 (256 MB, 60 s cut, 30 s lead, repeated runs, CSV and plots). The copy rate for 256 chunks still has to be measured there.
- No garbage collection of stray chunk files left by nodes that were down during a delete, or of old versions of an overwritten file. No schedule download, no authentication on the bridge.

## 2026-12-20: Phase 5: experiment tools E1 to E5 (runners, CSV, plots)
**Who:** with Claude Code
**Done:**
- Plan in `docs/plans/phase-5.md` (approved). Your choices: matplotlib, 5 runs, E3 on one machine.
- C++: `--replicas <1..3>` (runtime replication factor, default 3; D-033); `cuttest <on|off> [MB] [cut_s] [lead_s]` with one `SAMPLE` line per second (powered-copies histogram); `bench [MB] [runs]` (E3/E4); `recoverytest [MB] [rank]` (E5); `put_file` fills an optional `PutStats`; `disk_bytes()`; new executable `sv_bench` (E2, OpenMP only, D-034). `selftest` checks the number of copies and zones against N.
- `scripts\experiments.ps1` (E1 to E5, `-Only`, `-Runs`, `-Quick`, `-Out`; sanity checks; `env.txt`; logs in `experiments\logs`), `experiments\plot.py` + `requirements.txt` (PNG plots in the reference data-viz palette, `summary.md`). `test.ps1` also runs `sv_bench` (digest check) and `bench` with 2 copies.
- Docs: protocol 1b (new commands and the `RESULT` / `SAMPLE` keys), decisions D-033 to D-036, testing (method per experiment), setup 6c, README, team.

**Results so far:** the full `test.ps1` passes (6/6 unit tests, selftest, experiment tools, faulttest, bridge e2e 7/7, cuttest comparison, backend 20, frontend build + lint). `selftest` also passes with `--replicas 1` and `2`. `experiments.ps1 -Quick` passed every sanity check and produced all six PNGs and `summary.md` (checked by eye). Smoke numbers, **on battery** (not for the report): hashing speedup 4.1x on 8 threads (64 MB); upload 91 / 59 / 40 MB/s for N = 1 / 2 / 3, disk exactly N x size; crash detection 2.3 to 2.6 s, repair 0.2 to 0.6 s for 8 to 16 chunks; E1 at 16 MB: at-risk 57 chunk-seconds OFF vs 0 ON, worst read 2090 ms vs 84 ms.

**Differences from the plan:**
- The default `cuttest` cut now starts 16 s after scheduling (it was 10 s): the start is `lead + 10` for every lead time. Its checks and numbers are unchanged.
- E2 calls `sv_bench` once per run and thread count (one row per run) instead of one call with 5 repetitions, so the CSV has the same per-run shape as the others.
- `cuttest` waits up to 90 s (was 45 s) for the trim, for 256 MB.

**Known limit:** the E1 timeline samples pause while a probe read waits for a timeout (up to 2 s, mode OFF), so the plot can show the at-risk step a little longer than it was; the chunk-seconds numbers come from the continuous accumulator and are exact.

**Not done / next:**
- **The final full run** (`.\scripts\experiments.ps1`, about 40 min) on AC power, then copy `experiments/summary.md` into the Results table here and in `testing.md`. It was not run in this session because the laptop was on battery (51 %).
- Phase 6: report, slides, demo.

## 2026-12-20: Phase 5b: review of the whole project, two bugs found by the experiments, fixed
**Who:** with Claude Code
**Done:**
- Reviewed the pushed code and the first full experiment run (`docs/plans/phase-6.md`). Findings: (1) in E3 (3 nodes, 3 copies) two of five uploads aborted because all nodes were declared dead at once; (2) the aborted uploads left 191 and 479 MB of chunk files nobody knew about, which also skewed later E3/E4 disk numbers; (3) the committed results were measured on battery from an uncommitted tree; (4) `docs/` was git-ignored, so the documentation was not on GitHub.
- Instrumentation first: `poll_events` measures the gap since its previous call; `node_dead` events carry `silent=` and `poll_gap=`; `bench` and `cuttest` print `max_poll_gap_s` (and `stalls`).
- Reproduction: 15 runs of the 3-node 256 MB bench on this laptop did not fail again (longest gap 0.5 s, 1.1 s when the machine was slowed, hash time doubled). Evidence points to a machine-wide stall, not a node problem (all nodes dead at the same instant, all alive again 0.8 s later, one run took about 9 minutes). Not proven: the exact trigger (sleep, Defender, battery throttling).
- Tests written first: `HealthTracker::forgive` unit test; `faulttest` scenario 5 (simulated stall) and 6 (failed upload leaves no strays). Mutation check: with both fixes disabled they fail (6 false deaths, 41 strays); with them they pass.
- Fixes: D-037 stall guard (`kStallGapSec`, `HealthTracker::forgive`, event `coordinator_stall`), D-038 cleanup of a failed upload (`discard_strays`, event `upload_discarded`). The planned "any message counts as a heartbeat" and node-side changes were dropped on the evidence (decision D-037, "not done").
- D-039: `experiments.ps1` refuses full runs on battery or with uncommitted changes under `core\`; failed bench runs never enter the CSV; `plot.py` ignores `ok=0` rows. Power state detection fixed (charging counts as AC).
- `docs/` is no longer git-ignored (checked: no personal data in it).

**Results:** full `test.ps1` passes (6/6 unit tests, selftest, experiment tools, faulttest with 6 scenarios, bridge e2e 7/7, cuttest comparison, backend 20, frontend). `faulttest` detection of a real crash after a stall: 3.0 s.

**Not done / next:**
- The fixes must be committed (the runner refuses a dirty tree), then the **full experiment run on AC power from the clean commit** (about 45 min, nothing else running), then the plot review and the Results table.
- `docs/team.md`: names and GitHub users are still placeholders (needed from the team).
- Phase 6: report, slides, demo script.

## 2026-12-20: Phase 5b (continued): first full run on the fixed code, stalls in E1
**Who:** with Claude Code
**Done:**
- Full `experiments.ps1` on commit 0bd420e (merged fixes, AC power, clean tree): 34 min, E2 to E5 clean, **E1 pre-copy OFF runs 1 and 5 disturbed**: the coordinator paused for 283 s and 126 s in the middle of the cut (`max_poll_gap_s`; the other eight E1 runs 0.15 s). The stall guard worked (no false deaths, `stalls=1`); the cut ended 241 s / 117 s late, so those runs measure nothing. The runner had written the rows anyway.
- Looked for the cause: a watcher script (not in the repo) repeated E1 OFF and would attach `gdb` to all 7 processes after 6 s of silence. 18 runs: one 11 s pause (below the first trigger of 40 s, no stacks), no long one. Cause **not found** and not proven to be external; recorded honestly in D-040.
- Runner (D-040): disturbed runs (gap > 5 s) go to `disturbed.csv`, are repeated up to 3 times and listed in `summary.md`; real failures are never retried. `max_poll_gap_s` is now in every MPI result line (also `recoverytest`). Tested both ways: a normal quick run passes; with the threshold forced to 0.05 s every run is logged as disturbed, repeated 3 times and the run fails loudly.
- `coordinator_stall` now also records `heartbeats_waiting=` (how many heartbeats were queued: a coordinator-only pause leaves many, a frozen machine none) and prints a note; `SAMPLE` lines are flushed. No behaviour change.

**Results:** `faulttest` (6 scenarios), unit tests and `test.ps1 -Quick` pass.

**Not done / next:**
- The results in `experiments/` are still the **old battery run** (committed earlier); the new full run was written over them in the working tree (`git status` shows them modified) but contains the two disturbed E1 runs: **do not commit them**. A new full run with the updated runner is needed after these changes are committed; the laptop was on battery again at the end of this session.
- Team names, course details, dashboard screenshots, then Phase 6.

## 2026-12-21: Phase 5 closed: final full experiment run
**Who:** with Claude Code
**Done:**
- Full `experiments.ps1` on commit 5755b19 (clean tree, AC power, nothing else running): 28.3 min, exit 0, every sanity check passed. `disturbed.csv` was not created; `summary.md` reports no disturbed runs (largest coordinator pause below 0.3 s in E1).
- Results table filled in `docs/testing.md`; Phase 5 row in `docs/team.md` set to done.

**Results:** E1 at-risk chunk-seconds 912 (OFF) vs 0 (ON), worst read 2073 ms vs 78 ms, protected 2.4 s after the lead start. E2 speedup 3.97x on 8 threads. E3 one copy 111 to 186 MB/s upload, 3 copies 60 to 75 MB/s. E4 upload 189 / 105 / 76 MB/s for N = 1 / 2 / 3, disk exactly N x size. E5 detection 2.4 s, repair 1.26 s for 256 MB. The earlier long coordinator stalls (D-040) did not recur; their cause is still unknown.

**Not done / next:**
- The new `experiments/` files are not committed yet (owner to commit, suggested branch `feat/exp-final-results`). `README.md` also shows an uncommitted formatting change that removes the course line; check it before committing.
- Dashboard still not looked at in a browser (`demo.md` section 7); team names and GitHub users in `docs/team.md`, course details, screenshots.
- Phase 6: report, slides, demo (plan in `docs/plans/phase-6.md`, needs approval).

## 2026-12-21: Phase 6: report, slides and demo script (drafts)
**Who:** with Claude Code. Plan: `docs/plans/phase-6.md` (approved). Team: Bisma Maheen, Jawad Mansoor, Tania Khawar.
**Done:**
- `report/make_tables.py` reads `experiments/summary.md` and cross-checks the headline numbers against the `results.csv` files (stops on any difference); `report/make_figures.py` draws the architecture, upload sequence and blackout schematic and copies the six experiment plots; `report/build_report.py` builds `report/ShardVault_Report.docx` (15 pages) and `report/build_slides.py` builds `report/ShardVault_Slides.pptx` (14 slides, speaker notes). `report/check_report.py` compares every experiment table cell in the report with `summary.md` (all rows match). Own venv: `report/.venv` (python-docx, python-pptx, matplotlib, pymupdf).
- Rendered both files through Word and PowerPoint to PDF and looked at every page; fixed overlaps, orphaned table headers, raw markup in text and an over-strong claim (the E5 maximum total is 4.04 s, so the text now says "about 3.68 s on average").
- `docs/demo-script.md`: 6-minute script, pre-flight checklist, recovery table. `scripts\demo_blackout.ps1` (text fallback) was run: both modes, 1 min 26 s, download identical.
- Following the owner's decision, `README.md` was left as the owner edited it (course line removed); the course, instructor and university are placeholders in the report and slides.

**Not verified / open:**
- The dashboard steps of the demo were never run in a browser (still the Phase 4 item); rehearse once, take screenshots (none are in the report yet) and record a backup video.
- Placeholders (highlighted yellow): course, instructor, university, per-member contributions (Appendix B), the course rule on stating AI assistance.
- Design statements in the report come from `docs/` and the code; please read sections 3 and 4 against your own knowledge before submitting.
- The experiments were run on one machine (stated in the report).

## 2026-12-21: Phase 6 (continued): demo flow run against the real stack
**Who:** with Claude Code
**Done:** ran the demo steps of `docs/demo-script.md` once through the FastAPI endpoints against a real 7-rank cluster (ports 7072 / 8010, temporary data folder, 200 MB file): upload, crash and repair, a cut with pre-copy OFF and ON, download during the cut, delete. All steps behaved as the script says (numbers are in the script). The processes started for this were stopped afterwards.
**Not verified:** the browser screen itself (layout, colours, countdowns, the chart); no browser tool was available. Still to do by a team member: one rehearsal in the browser, screenshots, a backup video.

## 2026-12-21: Team guide
**Who:** with Claude Code
**Done:** `docs/team-guide.md`, a step-by-step guide for teammates: what the project is (plain words), tools to install, Git and GitHub setup, cloning `Xbisma/shardvault`, one-time project setup (build, backend venv, frontend packages), running it (dashboard, shell, demos), testing (`test.ps1` and each part, with the expected output), experiments and report rebuild, the daily Git workflow, a project map, troubleshooting and a glossary. Commands and expected outputs were taken from the scripts and `setup.md`; the install steps were not re-run on a clean machine.
**Note:** the README "Status" section still says Phase 5 is pending and does not link the guide; left unchanged (the README is edited by the owner).

## 2026-12-24: Review and six data-safety fixes
**Who:** Jawad Mansoor, with Claude Code
**Done:** reviewed the finished system, confirmed six defects by running it, wrote `scripts\safetytest.ps1`, fixed them (D-041). Report and slides updated to match.
**Results:** safetytest 17/17, unit tests, selftest, faulttest (28 checks), bench, recoverytest, cuttest comparison, bridge end-to-end 7/7 and backend 20 pass.
**Not verified:** these runs used a small stand-in for MPI (ranks as threads), because MS-MPI is not installed on that laptop. **Run `scripts\test.ps1` once on a machine with MS-MPI before the demo.** E1 to E5 were not repeated.

## 2026-12-24: Dashboard redesign
**Who:** Jawad Mansoor, with Claude Code
**Done:** rebuilt the dashboard after the redesign canvas (D-042): `src/components/City.tsx`, `src/components/Rooms.tsx`, `src/world.ts`, `src/useWorld.ts`; the old panels were removed. The coordinator's `files` reply now says which nodes hold each chunk, and there are two new events (`file_stored`, `file_downloaded`). Demo script, team guide and report section 3.7 updated. Four dashboard screenshots added to the report as Figures 4 to 7 (`report/figures/dashboard_*.png`); the old Figures 4 to 9 are now 8 to 13. The screenshots were taken on the stand-in for MPI described below.
**Results:** compared with the canvas picture by picture at 1440 px and 390 px with the same data: the only differences are which window a chunk sits in and the chart's history. Every button was tried in a browser against a running cluster. Bridge end-to-end 8/8, backend 20, frontend tests 8, safetytest 17/17, selftest, faulttest (28 checks), bench, cuttest comparison and the unit tests pass.
**Not verified:** same as above, the cluster was the stand-in for MPI (ranks as threads). A 200 MB file was tried on it too (upload 10.7 s, crash repaired in about 9 s, the page stayed smooth); the full demo script was not rehearsed.

## 2026-12-24: New look for the slides
**Who:** Jawad Mansoor, with Claude Code
**Done:** `report/build_slides.py` rewritten: same 14 slides in the same order, same numbers (read from `tables.json`), same speaker notes, now in the dashboard's night-city look with editable diagrams and charts. New pictures: `report/figures/slides_*.jpg`. Slide 13 also names the six data-safety fixes (D-041).
**Results:** all 14 slides checked as pictures in PowerPoint.

## 2026-12-24: Full test on real MS-MPI
**Who:** Jawad Mansoor, with Claude Code
**Done:** installed MS-MPI 10.1 and the MSYS2 build tools (g++ 16.2, CMake 4.5.2, Ninja 1.13.2) on Jawad's laptop and ran `scripts\test.ps1` on branch `fix/data-safety`. This closes the open point of the two entries above (data-safety fixes, dashboard redesign), which had only been run on the stand-in for MPI.
**Results:** ALL CHECKS PASSED in 202 s: unit tests 6/6, selftest, bench, faulttest, safetytest 17/17, bridge end-to-end 8/8, cuttest comparison (48 MB: at-risk 137.6 chunk-seconds without pre-copy, 0 with; slowest read 2060 ms and 69 ms), backend 20, frontend build, lint and 8 tests.
**Not done:** E1 to E5 were not repeated after the fixes; the numbers in the report and slides are from the runs before them.
