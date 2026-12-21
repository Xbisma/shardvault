# Testing & Experiments

> Status: **Phase 5 done**: final full run on 2026-12-21 (AC power, clean tree, commit `5755b19`, 28 min, 5 runs per configuration, no disturbed runs). Full tables in `experiments/summary.md`.
> Raw results go to `experiments/<name>/results.csv` and plots to `experiments/<name>/*.png`.

## Functional tests (continuous)
- Run everything with `.\scripts\test.ps1` (build, C++ unit tests, MPI selftest, faulttest, bridge end-to-end, cuttest, backend tests, frontend build + lint).
- Backend: `pytest` in `dashboard/backend` (20 tests, about 12 s, no cluster needed): `test_api.py` (every REST endpoint against a fake coordinator: round trip upload/list/download/delete, temp files removed, 404 / 422 / 503 mapping, invalid zone, rank, duration and name rejected before they reach the coordinator), `test_bridge_client.py` (replies out of order: a quick `snapshot` is answered while a slow `put` is pending; error replies become exceptions; the coordinator disappears and comes back, pending requests fail at once and the client reconnects), `test_health.py`. `tests/e2e` is skipped unless `scripts\bridgetest.ps1` runs it.
- Bridge end-to-end (`scripts\bridgetest.ps1`, about 40 s, Phase 4): starts the real 7-rank cluster with `--bridge 7071` on a temp folder and drives it through the FastAPI app: six alive nodes; upload 8 MB, list, download byte-identical; unknown file is 404; crash node 3 and see it DEAD within 6 s, restore it; with lead 4, cut B in 8 s for 6 s and see node 3 go LEAVING, OFF, ALIVE with a `protected` event and no `node_dead`; **snapshots keep answering in under 1 s during a 96 MB upload**; delete frees every chunk file on disk; `shutdown` ends the coordinator with exit code 0.
- C++ unit tests (`ctest --test-dir build`, 6 tests; Phase 5b adds `HealthTracker::forgive` cases to `test_health_tracker`): `test_bridge` (Phase 4, loopback sockets, no MPI: two lines in one packet and a line split over two packets arrive in order, a reply reaches the right connection with its id, malformed JSON and non-objects get an error reply and are not queued, a line over 64 KB is refused and the connection still works, a disconnected client is cleaned up, a port in use is reported, `stop()` is prompt and repeatable), `test_health_tracker` (fake clock: 2.9 s alive, exactly 3.0 s alive, 3.1 s dead, revival, several deaths in one check), `test_repair_planner` (never targets a holder or a dead node, prefers a new zone, falls back to the same zone, least-loaded, rotating source, fewest-copies-first queue), `test_sha256` (FIPS known-answer vectors incl. the 2-block padding case and 1,000,000 x 'a', plus parallel == sequential), `test_chunk_store` (put/get round-trip, overwrite heals a damaged copy, unknown chunk, empty chunk, `remove`), `test_schedule` (Phase 3: on / leaving / off boundaries, two cuts on one zone, two zones at once, total-blackout detection, `next_event`, `uncut`, `stop`, save and reload, damaged file). Phase 3 also extends `test_repair_planner` (leaving nodes are never targets and do not count, a chunk held only by leaving nodes still gets a source, B and C leaving gives desired = 2 in zone A, the trim victim rules) and `test_health_tracker` (`set_dead`).
- MPI selftest (`mpiexec -n 7 build\shardvault.exe selftest [MB]`, Phase 1): uploads a pseudo-random file whose last chunk is partial, checks that every chunk has 3 replicas in 3 different zones, downloads and compares byte by byte, then damages one stored replica and checks the download is still correct and the damage was detected by its SHA-256. Phase 4 adds delete checks: a second file shares chunks with the first; `rm` frees only the chunks no other file uses, they disappear from the nodes' disks, the shared chunks survive and that file still downloads byte-identical, deleting it frees the rest, deleting an unknown file is refused.
- MPI faulttest (`mpiexec -n 7 build\shardvault.exe faulttest [MB]`, about 25 s, Phase 2, extended in Phase 5b), an initial upload plus six scenarios (the last two found by experiment E3):
  1. node 3 crashes: declared dead after 2 to 4.5 s; download correct and upload works while it is down; automatic repair back to 3 live copies in 3 zones; restore.
  2. nodes 1 and 4 (different zones) crash: repair and correct download; restore.
  3. nodes 3, 4, 5, 6 crash (zones B and C lose power): repair gives every chunk 2 live copies, both in zone A; download and upload still work from zone A alone; restore.
  4. node 5 crashes in the middle of a 40 MB upload: the upload completes (about 2.5 s longer), chunks written after the crash have 2 copies and none on node 5, download correct, repair back to 3 copies, restore.
  5. (Phase 5b) the machine freezes for 5 s (simulated: the coordinator's last look and every node's last heartbeat are 5 s old): nobody is declared dead, `coordinator_stall` is logged, a real crash afterwards is still detected (2 to 4.5 s). Without the guard: 6 false deaths.
  6. (Phase 5b) an upload fails halfway (zones B and C die, the write quorum is lost): nothing is committed and no chunk file unknown to the metadata stays on the live nodes. Without the cleanup: 41 stray files.
- MPI cuttest (`mpiexec -n 7 build\shardvault.exe cuttest <on|off> [MB]`, about 45 s each, Phase 3): one blackout of zones B and C with the pre-copy feature on or off. It checks that the schedule is executed at the right time, no chunk is ever without a powered copy, a download in the middle of the cut and the final download are byte-identical, and that after the quiet period every chunk is back to exactly 3 copies in 3 zones, also on disk (trimming). It prints one `RESULT` line. `scripts\cuttest.ps1` runs both modes on fresh data folders and compares them (see E1 below).
- `scripts\test.ps1` runs all of this; `scripts\test.ps1 -Quick` skips faulttest, bridgetest and cuttest.
- Demo: `scripts\demo_blackout.ps1` (Phase 3, blackout with pre-copy on and off) and `scripts\demo_failure.ps1` runs a short crash, repair and restore story and prints `events.csv`.

> **Disturbed runs (D-040):** a run in which the coordinator paused for more than 5 s is kept in `<exp>\\disturbed.csv`, repeated, and listed in `summary.md`; the tables use only undisturbed runs.
>
> **How to run (Phase 5):** `.\scripts\experiments.ps1` (all, 5 runs, about 40 min, on AC power) or `-Only E1,E5`, `-Runs n`, `-Quick` (smoke sizes, about 4 min). Each configuration runs on a fresh temp data folder. Output: `experiments/<exp>/results.csv` + PNG, `experiments/summary.md` (mean and min to max), `experiments/env.txt` (machine state). Decisions D-033 to D-036.

## E1: Pre-emptive replication vs reactive repair (main experiment)
- **Setup:** store 256 MB (plus a 4 MB probe file). Schedule a 60 s power cut of zones B and C, starting 40 s after it is scheduled.
- **Runs:** (a) schedule feature **off**: repair only after heartbeat timeout; (b) feature **on**: 30 s lead time. 5 runs of each.
- **Measure:** time each chunk spends with fewer than 2 copies on powered nodes (at-risk chunk-seconds) and with none (unavailable); probe reads of the small file once per second (ok, with a timeout, degraded, failed; latency); a byte-identical download in the middle of the cut; copies made before the cut, time to protect, surplus trimmed afterwards.
- **Expectation:** (b) has close to zero under-replicated time and no failed reads.
- **Command:** `cuttest <off|on> 256 60 30` (metrics use the physical state of the nodes in both modes). Plots: `e1_comparison.png` (OFF vs ON), `e1_timeline.png` (chunks at risk per second of run 1, lead and cut windows shaded; from the `SAMPLE` lines).

## E2: OpenMP hashing speedup
- Hash 256 MB of 1 MB chunks with 1, 2, 4 and 8 threads: `sv_bench hash 256 <p> 1`, 5 runs. No MPI, no disk (D-034); every parallel result is compared with a sequential pass.
- Report time, speedup `T1/Tp` (per run) and efficiency `speedup/p`. Plot: `e2_speedup.png` with the ideal line. The laptop has 4 cores / 8 hardware threads, so p = 8 uses hyper-threading.

## E3: Scaling with storage nodes
- Upload/download throughput of a 256 MB file with 1 to 6 storage nodes (`mpiexec -n 2..7 ... bench 256 5`), in two series: one copy per chunk (`--replicas 1`, pure spreading) and the normal min(3, nodes) copies.
- All processes share one laptop's 4 cores, memory and disk, so more nodes do not add hardware: the curve shows the coordinator and the shared machine as the limit, not a cluster's scaling. Plot: `e3_scaling.png`.

## E4: Replication overhead
- Upload/download time and disk use with replication factor 1, 2 and 3 on 6 nodes (`--replicas N bench 256 5`), to show what fault tolerance costs. Plot: `e4_replication.png`.

## E5: Crash recovery time
- Crash node 3 holding part of a 64, 128 or 256 MB file (`recoverytest <MB> 3`, 5 runs each). Measure crash to "dead" (detection, about 2 to 3 s) and dead to every chunk back at 3 copies (repair, at most 4 copies in flight). Plot: `e5_recovery.png`.

## Preliminary measurements (Phase 1 smoke test, not the final experiments)
Laptop, 8 hardware threads, all 7 ranks on one machine, 128 MB selftest, 1 MB chunks:

| OpenMP threads | 1 | 2 | 4 | 8 |
|---|---|---|---|---|
| Hash time for 128 MB (s) | 0.569 | 0.331 | 0.200 | 0.141 |
| Speedup | 1.0x | 1.7x | 2.8x | 4.0x |

256 MB upload with 3 replicas: about 2.8 s (91 MB/s); download about 1.2 s (212 MB/s).
These numbers are only a sanity check. The real runs (repeated, with averages) are done in Phase 5.

### Phase 2 smoke results (faulttest, 16 MB main file, 3 runs)
| Measurement | Value |
|---|---|
| Crash to "node dead" | 2.9 to 3.0 s (3 s after the last heartbeat) |
| Dead to every chunk repaired (1 node, 22 chunks) | 0.1 to 0.5 s |
| Dead to every chunk repaired (zones B and C, 4 nodes) | about 0.3 s |
| Upload while a node has crashed, not yet detected | about 2.5 s longer (one request timeout), no data loss |
| Failed repairs after the cancel-on-death fix | 0 (before: up to 8 repairs waited 5 s for a crashed node) |

The 256 MB throughput is unchanged from Phase 1: about 93 MB/s upload, about 200 MB/s download.

### Phase 3 smoke results (cuttest, 48 MB + 4 MB probe, 54 unique chunks, B and C off for 10 s, lead 6 s)
| Metric | pre-copy OFF | pre-copy ON |
|---|---|---|
| at-risk chunk-seconds (fewer than 2 powered copies) | 139 to 146 (about 2.6 s per chunk) | 0.0 |
| unavailable chunk-seconds (0 copies) | 0.0 | 0.0 |
| probe reads ok / with timeouts / degraded / failed | 26 of 27 / 1 to 2 / 0 / 0 | 28 of 28 / 0 / 0 / 0 |
| probe latency, maximum | about 2.05 s (one request timeout) | 63 to 72 ms |
| copies made before the cut | 0 | 54 (52 MB), all protected 0.5 s after the lead window started |
| surplus copies trimmed after the power returned | 54 | 54 |
| failure detected | 2.4 s after the cut | n/a (planned, no `node_dead`) |

Several runs, plus the complete `test.ps1`. These are smoke numbers on one laptop, not the final E1.

## Results

Final full run, 2026-12-21, one laptop (i5-1145G7, 4 cores / 8 threads, 16 GB), all MPI ranks on the same machine. Values are means (min to max in `experiments/summary.md`).

| Exp | Date | Result summary | Data |
|---|---|---|---|
| E1 | 2026-12-21 | Blackout, 256 MB, 60 s cut, 30 s lead. At-risk chunk-seconds: 912 with pre-copy OFF, **0** with ON (5 of 5 runs). All 262 chunks protected 2.4 s after the lead window started. Worst probe read 2073 ms (OFF) vs 78 ms (ON). No unavailable chunks in either mode. | `experiments/e1/` |
| E2 | 2026-12-21 | OpenMP SHA-256, 256 MB: 242 MB/s on 1 thread, 958 MB/s on 8. Speedup 1.84 / 3.25 / 3.97 for 2 / 4 / 8 threads (efficiency 0.50 at 8: 4 physical cores). | `experiments/e2/` |
| E3 | 2026-12-21 | Scaling with 1 to 6 nodes. One copy: upload 111 to 186 MB/s. Min(3, nodes) copies: upload 103 (1 node), 80 (2), 60 (3), 69 to 75 (4 to 6) MB/s. All nodes share one machine, so this shows protocol behaviour, not network scaling. | `experiments/e3/` |
| E4 | 2026-12-21 | Replication overhead, 256 MB, 6 nodes. Upload 189 / 105 / 76 MB/s for 1 / 2 / 3 copies; download 330 / 180 / 174 MB/s; disk exactly 256 / 512 / 768 MB. | `experiments/e4/` |
| E5 | 2026-12-21 | Crash recovery of one node: detection 2.4 s; repair 0.35 / 0.63 / 1.26 s for 64 / 128 / 256 MB (about 100 MB/s); total 2.7 to 3.7 s. | `experiments/e5/` |

Limits: single machine (no real network), 1 MB chunks, 5 runs each. E1 timeline samples pause during a probe timeout (see the Phase 5 log).
