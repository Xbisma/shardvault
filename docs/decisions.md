# Decision Log

Each decision gets a dated entry: what was decided, why, and what else was considered.
Add new entries at the bottom and never delete old ones; if a decision changes, write a new entry that replaces it.

---

### D-001: C++17 for the MPI/OpenMP core (2026-12-20)
**Decision:** Write the coordinator and storage nodes in C++17.
**Why:** MPI and OpenMP are native to C/C++, so we get real OpenMP threads for the speedup experiment. The STL gives maps and vectors for metadata.
**Considered:** C (more manual code); Python + mpi4py (no real OpenMP, so the speedup results would be weak).

### D-002: Native Windows toolchain: MS-MPI + MSYS2 g++ (2026-12-20)
**Decision:** Use Microsoft MPI 10.1 as the runtime, MSYS2 UCRT64 g++ 16 with `-fopenmp`, and CMake + Ninja.
**Why:** The team develops on Windows, and this needs no Linux VM. The MSYS2 `msmpi` package lets g++ link against MS-MPI.
**Considered:** WSL2 + OpenMPI (closer to Linux clusters, but every member would need WSL); Visual Studio MSVC (OpenMP 2.0 only).
**Note:** MS-MPI implements MPI 2.x. We avoid MPI-3-only features such as `MPI_Mprobe`.

### D-003: Zones fixed by rank (2026-12-20)
**Decision:** Rank 0 is the coordinator. Ranks 1–2 are zone A, 3–4 zone B and 5–6 zone C (`zone_of()` in `config.hpp`).
**Why:** The setup is simple and easy to show in the demo. Each zone has 2 nodes, so a chunk can move within a zone too.

### D-004: Dashboard talks to MPI through a TCP JSON bridge (2026-12-20)
**Decision:** The coordinator runs a Winsock server thread on `127.0.0.1:7070` that speaks newline-delimited JSON. FastAPI is a separate client process.
**Why:** `mpiexec` processes cannot be called directly from Python. A socket keeps the two worlds separate and easy to test. Only the main thread calls MPI (`MPI_THREAD_FUNNELED`), and the socket thread passes requests through a queue.
**Considered:** mpi4py inside FastAPI (mixes web server and MPI lifecycles); file-based queue (slow, messy).

### D-005: Vendored header-only C++ dependencies (2026-12-20)
**Decision:** Copy `nlohmann/json` v3.12.0 into `core/third_party/`, and add a small SHA-256 implementation there in Phase 1.
**Why:** Every teammate builds without installing or linking extra libraries.
**Considered:** OpenSSL from MSYS2 (works, but adds a link step and DLL setup).

### D-006: Crashes and power cuts are simulated (2026-12-20)
**Decision:** All ranks run on one laptop. A "crashed" or "powered-off" node stays alive as a process but stops answering and stops sending heartbeats.
**Why:** It is safe and repeatable, and the node can be restored without restarting `mpiexec`. Killing an MPI rank would abort the whole job under MS-MPI.

### D-007: Repository and workflow (2026-12-20)
**Decision:** Private GitHub repo `shardvault`, made public after submission. `main` is protected. Work happens on `feat/<area>-<topic>` branches merged through PRs, and commit messages follow Conventional Commits (`feat:`, `fix:`, `docs:`, `test:`, `chore:`).

### D-008: Content-addressed chunks (2026-12-20)
**Decision:** A chunk's id is the SHA-256 of its bytes, and it is stored as `<sha256>.chunk`. The file metadata lists the chunk ids in order.
**Why:** The hash that proves integrity is also the name, so a copy whose bytes do not match its id is detectably bad. A hash-verified copy is by construction the right content, so the "R + W > N" quorum cannot return stale data for a chunk. Overwriting a file creates new chunk ids and a new metadata version, so an old chunk is never silently changed. Identical chunks are stored once per node.
**Trade-off:** Old chunks of an overwritten file stay on disk (no garbage collection or delete yet). *Changed by D-041.*

### D-009: Write quorum W=2 of the copies sent, drain all acks (2026-12-20)
**Decision:** A chunk is committed when at least `min(2, copies sent)` nodes acknowledge (*changed by D-041: always 2*). In Phase 1 the coordinator still waits for every ack of a batch, so no reply is left in the MPI queue.
**Why:** It keeps the protocol simple and correct while all nodes are alive. Phase 2 adds timeouts so a dead node does not block an upload.
**Note:** With fewer than 3 zones populated (fewer than 5 storage nodes) a chunk gets fewer than 3 copies. That is only used for the scaling experiment (E3).

### D-010: Batches of 32 chunks (2026-12-20)
**Decision:** Uploads and downloads move 32 chunks (32 MB) at a time: read, hash in parallel, send, collect acks.
**Why:** Memory stays bounded for large files (256 MB uploads use about 32 MB of buffers), and each batch gives OpenMP 32 independent chunks to hash.

### D-011: Storage nodes poll instead of blocking (2026-12-20)
**Decision:** Nodes loop on `MPI_Iprobe` and sleep 100 µs when there is nothing to do.
**Why:** MS-MPI busy-waits inside blocking calls. Six idle nodes at 100% CPU would compete with the coordinator's OpenMP threads and distort the speedup measurements. The cost is up to 0.1 ms extra latency per message.

### D-012: Global request ids and timeouts (2026-12-20, replaces the "drain all acks" part of D-009)
**Decision:** Every request gets an id from a coordinator-wide counter. Replies outside the current request range are dropped. A request waits at most 2 s without any reply (`kRequestTimeoutMs`); a node that stays silent is skipped.
**Why:** A crashed node must not block uploads or downloads. With per-batch ids a late answer could be taken for the answer to a newer request; with global ids it is recognisable.
**Effect:** An upload while a node has crashed but is not yet declared dead takes about 2 s longer, then succeeds with the remaining copies (W=2).

### D-013: Failure detection by heartbeat silence (2026-12-20)
**Decision:** Nodes send a heartbeat every 1 s; the coordinator declares a node dead after **more than 3 s** of silence. The `crash` command only tells the node to stop answering. The coordinator learns about it the normal way, through the missing heartbeats.
**Why:** The measured detection time is the real one. Crash-to-detection takes about 2 to 3 s, because the last heartbeat can be up to 1 s older than the crash.
**Note:** The heartbeat carries no chunk count (planned earlier); the coordinator already knows what each node holds.

### D-014: Chunk table with one entry per unique chunk; metadata format 2 (2026-12-20)
**Decision:** `metadata.json` now has a global `chunks` table (hash to size and holders), and files only list chunk ids. Old Phase 1 files are converted when read.
**Why:** The same chunk can appear in several files (content addressing). Repair and the metrics must treat it once, with one list of holders.

### D-015: Repair design (2026-12-20)
**Decision:** The coordinator wants `min(3, live nodes)` live copies per chunk. It repairs fewest-copies-first, up to 4 at once, copying node-to-node (the coordinator only sends the order and receives the confirmation). Target: a live node without the chunk, preferring a zone with no live copy, then least loaded. Source: a live holder, rotating. A timed-out repair is retried (3 attempts). Repairs that involve a node that has just been declared dead are cancelled at once.
**Why:** Data does not pass through the coordinator, so repair does not slow it down. Zone preference keeps copies on different power lines, which is the point of the project. Cancelling at death removes a 5 s wait that a test showed (nodes that fail together are detected up to 1 s apart).
**Decision:** Chunks that lose every live copy are reported as unavailable and are not repaired; their holders may come back.

### D-016: Placement fills up with extra nodes when zones are down (2026-12-20)
**Decision:** Placement takes one live node per zone first. If fewer than `min(3, live nodes)` were found, it adds the least-loaded other live nodes.
**Why:** With zones B and C off, an upload would otherwise get a single copy in zone A. Now it gets 2 (both nodes of zone A), which meets W=2.

### D-017: A restored node keeps its chunks (2026-12-20)
**Decision:** A node that comes back is trusted with the chunks on its disk; they count as copies again (the SHA-256 check on every read protects against damaged ones). Chunks may then have more than 3 copies, and extra copies are not removed. Trimming is planned for Phase 3 (done: see D-023).
**Why:** Simple and safe: a stale copy cannot exist, because chunks are content-addressed and never change.

### D-018: stdin reader thread and script files (2026-12-20)
**Decision:** stdin is read by a helper thread that only fills a queue (no MPI calls, so `MPI_THREAD_FUNNELED` is respected). The main thread runs the event loop. A `--script <file>` option runs commands from a file.
**Why:** The coordinator must keep handling heartbeats while it waits for input. `crash` and `restore` only last as long as `mpiexec` runs, so a demo needs several commands in one run: interactively or from a script (`scripts/demo_failure.ps1`).

### D-019: Nodes keep spinning while a send is in flight (2026-12-20)
**Decision:** A node sleeps 100 µs when idle, but yields (no sleep) while a non-blocking send is pending.
**Why:** A large `MPI_Isend` only advances while the node calls into MPI. With the sleep, 256 MB downloads fell from 200 MB/s to 33 MB/s. Measured, then fixed.

### D-020: The power simulator and the coordinator's policy are separate (2026-12-20)
**Decision:** The "world" part executes the schedule on the nodes (crash/restore `CONTROL` messages) and always runs. The "policy" part (`precopy on|off`) decides whether the coordinator also reads the schedule to prepare. A power cut is a crash that was scheduled, so the nodes have no new behaviour.
**Why:** With the feature off, the same physical blackout happens and the coordinator only learns of it through missing heartbeats, exactly as in Phase 2. That makes experiment E1 a fair comparison of one variable.

### D-021: `up`, `staying` and `powered` (2026-12-20)
**Decision:** Node states are ALIVE, LEAVING, OFF and DEAD. Three functions replace the scattered `tracker_.alive` checks: `up` (can answer now), `staying` (up and not leaving; these copies count and these nodes get new writes and repair targets) and `powered` (the simulator's physical truth, used by the metrics). Reads prefer staying replicas and may use leaving ones. A repair source prefers a staying holder but accepts a leaving one.
**Why:** The rules cannot drift apart. A chunk whose only copies are on zones that are about to go dark still has a source, so it can be saved. `NodeView.leaving` is the last field so the Phase 2 tests compile unchanged.
**Fallback:** if no node stays on at all, uploads use the nodes that are up rather than refuse.

### D-022: The schedule is stored in wall-clock time; cuts are never rejected (2026-12-20)
**Decision:** `<data-dir>/schedule.json` holds `PowerCut {id, zone, start, duration}` in seconds since 1970, written after every change and read at start-up (cuts that are over are dropped). `cut <zone> in <s> for <s>` is for demos and tests, `at HH:MM` (next occurrence) for real schedules. `power <zone> off|on` is an immediate manual cut (a cut with a very long duration that `on` ends). A schedule that leaves no zone powered only prints a warning.
**Why:** A cut is a physical event, not something the system may refuse. Wall-clock times let a restart during a cut re-apply it. The documented limit stays: at least one zone must have power.

### D-023: Trimming surplus copies (2026-12-20, closes D-017)
**Decision:** After `kTrimGraceSec = 10` s without node state changes, repairs, LEAVING nodes or running put/get, a chunk with more staying copies than `min(3, staying nodes)` loses the surplus. Victim: a node in a zone that has more than one copy, most loaded first (then highest rank); never below the target; the last copy of a zone is kept while another choice exists. Metadata is updated first, then the node gets a new `DELETE` message (tag 5, header only, no reply).
**Why:** Pre-copies plus the returning nodes leave 4 or more copies. A lost `DELETE` leaves only a stray file, never a missing copy. Messages from the coordinator to one node are ordered, so `DELETE` then `PUT_CHUNK` cannot swap.

### D-024: Metrics follow the physical state; heartbeats from a dark zone are ignored (2026-12-20)
**Decision:** Chunk-seconds below 3, below 2 and with 0 copies count copies on `powered` nodes, not on nodes the failure detector believes alive. `cuttest` adds a read probe (once per second). A heartbeat that arrives from a node whose zone has no power is dropped.
**Why:** The detector's belief hides the 2 to 3 s the blind coordinator spends not knowing, which is exactly what E1 measures. A heartbeat sent just before the cut but delivered after it would otherwise revive a node that is off.
**Effect:** `health` now prints "powered" chunk-seconds; Phase 2's numbers counted from detection, these count from the crash.

### D-025: A repair starts as soon as another finishes (2026-12-20)
**Decision:** `poll_events` runs the repair tick right after processing a repair confirmation, not only every 50 ms.
**Why:** Before a cut the copy rate decides whether the lead time is enough. Measured: 54 chunks are protected in about 0.5 s.

### D-026: Margins of the E1 comparison (2026-12-20)
**Decision:** `cuttest.ps1` requires, with the feature off, at-risk chunk-seconds of at least 2 s times the number of chunks (the plan said 3 s). The scenario: 48 MB, B and C off for 10 s starting 10 s after the setup, lead time 6 s.
**Why:** The failure detector fires 3 s after the node's *last* heartbeat, which was up to 1 s before the cut, so the blind period is 2 to 3 s. Measured: about 2.6 s per chunk (142 chunk-seconds for 54 chunks).

### D-027: Bridge threads do sockets only; the main thread runs every request (2026-12-20)
**Decision:** The bridge (accept thread and one reader thread per connection) reads JSON lines into a queue and has no MPI calls. The coordinator's main thread takes requests, runs them and writes the replies (a socket send is not an MPI call). *Quick* operations (snapshot, files, events, crash, restore, cut_add, cut_remove, power, precopy, lead) are also answered inside `poll_events`; *heavy* ones (put, get, delete, shutdown) wait in a queue and run one at a time from the main loop. A flag stops `serve_bridge` from running recursively.
**Why:** MPI is initialised with `MPI_THREAD_FUNNELED` (D-004). `put` and `get` already call `poll_events` while they wait, so quick operations stay live during a long upload; the end-to-end test checks that snapshots answer in under 1 s during a 96 MB upload. `faulttest` already crashes nodes in the middle of an upload, so these operations are safe there.
**Considered:** one thread per request that calls into the coordinator (needs MPI_THREAD_MULTIPLE and locks around all state).

### D-028: Files move by local path, not through the socket (2026-12-20)
**Decision:** FastAPI streams an upload to a temp file and sends its path in `put`; for `get` it chooses a temp path and the coordinator writes the file there. The temp file is removed afterwards.
**Why:** A 256 MB file would otherwise be base64-encoded into JSON and held in memory three times. Everything runs on one laptop anyway (D-006).
**Limit:** the API and the coordinator must share a disk.

### D-029: The bridge listens on 127.0.0.1 only and has no authentication (2026-12-20)
**Why:** A local demo tool; binding to the loopback address is the protection. The port is not shared with other programs on Windows (no `SO_REUSEADDR`). A port already in use is reported and the coordinator exits with code 2.

### D-030: File delete uses reference counting across files (2026-12-20)
**Decision:** `rm` removes the file from the metadata first. Each of its chunks that no other file lists is forgotten, repairs for it are dropped, and every holder that is up gets a `DELETE` (the Phase 3 message). Chunks shared with another file stay.
**Why:** Chunks are content-addressed (D-008), so two files can share a chunk. The metadata is changed first as in trimming (D-023): a node that is down, or a lost `DELETE`, leaves a harmless stray file, never a missing copy. A late `REPLICA_ACK` for a deleted chunk finds no repair and is ignored.
**Not done:** garbage collection of stray files on nodes that were down, and of old versions of an overwritten file (D-008). *Done in D-041.*

### D-031: The dashboard polls `/snapshot` every second (2026-12-20)
**Why:** Heartbeats are one second apart, so nothing is lost, and a poll is simple, robust and easy to test (no reconnect logic). One request returns nodes, zones, cuts and health; events are fetched incrementally with `since`. The chart history is kept in the browser. FastAPI fails fast for one second after a refused connection, because Windows takes about 2 s to refuse one.
**Considered:** WebSocket push (smoother, but needs reconnects and a background task in FastAPI).

### D-032: With `--bridge`, the end of stdin does not stop the coordinator (2026-12-20)
**Decision:** Without `--bridge` nothing changes. With it, the coordinator keeps running after stdin ends and stops on `quit` or the bridge operation `shutdown`.
**Why:** The dashboard and the end-to-end test start it without a terminal. The `cut_remove` argument is named `cut_id`, because `id` is the request id.

### D-033: The replication factor can be set at run time, for experiments (2026-12-20)
**Decision:** `--replicas N` (1 to 3, default 3 = `kReplicationFactor`) sets the copies per chunk: placement keeps the one-per-zone choice and then the N least-loaded zones; repair, trimming and health use N; the write and read quorum are `min(2, N)`.
**Why:** Experiment E4 measures what fault tolerance costs, which needs N = 1 and 2; E3 needs N = 1 to isolate the effect of spreading data over more nodes. With the default nothing changes (the full `test.ps1` passes; `selftest` also passes with N = 1 and 2).
**Limit:** meant for a fresh data folder: on a folder written with another N, repair or trimming changes the stored copies (a warning is printed).

### D-034: E2 measures hashing alone, with a separate executable (2026-12-20)
**Decision:** `sv_bench hash <MB> <threads> [reps]` (no MPI) hashes in-memory 1 MB chunks with the same `#pragma omp parallel for schedule(dynamic)` loop as `put_file`, after one untimed warm-up pass, and compares every parallel result with a sequential pass.
**Why:** Inside an upload, hashing time is mixed with disk reads and MPI sends, and the six storage-node processes compete for the same cores. A separate program measures only the parallel part of the speedup question.

### D-035: Experiment harness: PowerShell to CSV, Python/matplotlib to plots (2026-12-20)
**Decision:** `scripts\experiments.ps1` runs every configuration on a fresh temp data folder, parses the `RESULT` / `SAMPLE` lines into `experiments/<exp>/results.csv`, records the machine state in `experiments/env.txt` (CPU, cores, RAM, OS, power source and plan, compiler, MPI, commit) and runs `experiments/plot.py` (own venv, matplotlib only) for the PNGs and `summary.md`. Sanity checks (E1 ON at-risk below 1, E2 digests, E4 disk = N x size, E5 detection 2 to 4.5 s) make a wrong run visible. Plots show the mean with min-to-max whiskers.
**Why:** The same parsing approach as `cuttest.ps1`; the CSVs stay readable in Excel; matplotlib gives report-quality PNGs. All ranks run on one laptop, so the results are one machine's: the report says so, and the run must be on AC power (on battery the CPU is throttled; the script warns).

### D-036: Final parameters of the experiments (2026-12-20)
**Decision:** E1: 256 MB, zones B and C off for 60 s, lead 30 s, the cut starting 40 s after it is scheduled (`lead + 10`, so the whole lead window is observed). E2: 256 MB, 1/2/4/8 threads. E3: 256 MB, 1 to 6 nodes in two series, N = 1 and N = min(3, nodes). E4: 256 MB, N = 1/2/3 on 6 nodes. E5: 64/128/256 MB, crash node 3. Five runs of everything.
**Why:** The sizes come from the original roadmap; five runs show the spread. The default `cuttest` (used by `test.ps1`) keeps 48 MB / 10 s / 6 s, so its cut now starts 16 s after scheduling instead of 10 s; the checks are unchanged.

### D-037: A stalled coordinator must not declare the nodes dead (2026-12-20)
**Decision:** `poll_events` measures the gap since its previous call. If it is longer than `kStallGapSec` (1.5 s, half the heartbeat timeout), the coordinator was not looking (or the whole machine was frozen): after draining the heartbeats it calls `HealthTracker::forgive(now)`, which gives every live node a fresh timeout, and logs `coordinator_stall`. A node that really crashed is still declared dead 3 s after the stall ends.
**Why:** Experiment E3 (3 nodes, 3 copies, on battery) showed all nodes declared DEAD at the same instant, every chunk "back to 0 live copies", all ALIVE again 0.8 s later, and two uploads aborted. One run took about 9 minutes. Fifteen repeat runs did not reproduce it (longest gap between two looks: 0.5 s; 1.1 s when the machine was slowed), so the cause is a machine-wide stall, not a node bug: after a freeze every process wakes up, the coordinator checks first and sees heartbeats that are 3 s old. `faulttest` scenario 5 reproduces exactly that signature (6 false deaths without the guard, 0 with it).
**Considered and not done:** counting any message from a node (ack, chunk data) as a heartbeat, and sending heartbeats between chunk writes in the node. The measurements gave no evidence that nodes starve their own heartbeats (a node checks its timer between every message), and neither change helps when everything is frozen.

### D-038: A failed upload deletes the copies it already wrote (2026-12-20)
**Decision:** `put_file` remembers every (chunk, node) it sent; if the upload fails before the commit, a guard sends `DELETE` for each pair the metadata does not know (a copy of a chunk that another file also uses is kept). Nodes that are down keep a harmless stray file, as with delete (D-030).
**Why:** The aborted E3 uploads left 191 and 479 MB of chunk files that no metadata entry referred to and nothing would ever delete; the later E3/E4 disk numbers were wrong because of them. `faulttest` scenario 6 (zones B and C die in the middle of an upload) found 41 stray files without the guard and 0 with it.

### D-039: The experiment runner refuses unrepeatable runs (2026-12-20)
**Decision:** `scripts\experiments.ps1` exits with code 2 for a full run on battery power (`-AllowBattery`) or with uncommitted changes under `core\` (`-AllowDirty`). A benchmark run with `ok=0` is reported as a failed check and never written to the CSV; `plot.py` also ignores such rows and warns. The power state is read correctly (charging and fully charged count as AC).
**Why:** The first full run was done on battery from an uncommitted tree: `env.txt` could not describe the code or the machine that produced the numbers, and one failed run was averaged in as 0.0 MB/s.

### D-040: Runs disturbed by the machine are kept apart, repeated and reported (2026-12-20)
**Decision:** A run whose `max_poll_gap_s` exceeds 5 s (the normal value is below 0.4 s) is *disturbed*: `experiments.ps1` writes it to `<exp>\disturbed.csv`, repeats it (up to 3 attempts), and `summary.md` lists every disturbed run. The same rule applies to every mode and experiment. A run that fails with a normal gap is a real failure: no retry, a failed check, no CSV row.
**Why:** The first full run on a clean tree (commit 0bd420e, AC power) had two E1 runs (pre-copy OFF, runs 1 and 5) in which the coordinator paused for 283 s and 126 s in the middle of the cut (the power came back 241 s and 117 s "late"; no node was declared dead, the stall guard held). Watching 18 more runs of the same scenario with `gdb` ready to take stacks showed one 11 s pause and no long one, so the cause was not found. The pauses are rare (3 in about 28 E1 runs), of very different length and in different places, which points to the environment (the OS pausing a process: antivirus, power management, scheduling) and not to one code path. Averaging such a run in would put minutes of pause into a measurement of seconds; hiding it would be dishonest, so it is excluded by a fixed rule and disclosed.
**Not proven:** the exact trigger. If the pauses were a defect of ours (for example a blocking MPI call) they would appear in the ON runs and in E3/E4/E5 as well; so far they did not (E2 to E5 and E1 ON had none in the full run).

### D-041: Data-safety fixes after the final review (2026-12-24)
Six defects were found by reviewing and running the finished system. `scripts\safetytest.ps1` was written first: 13 of its 17 checks failed on the old code, all pass now.

| Defect | Decision |
|---|---|
| A damaged `metadata.json` meant "start empty", and the next save overwrote it | Two identical files are kept (`metadata.json`, `metadata.json.bak`). If one is damaged the other is used. If neither can be read, or there is no metadata but the nodes hold chunks, the program **refuses to start** |
| Overwriting a file left the old version's chunks on disk forever | `release_chunks()` (shared with `rm`) frees the chunks that no file uses any more |
| A damaged copy was skipped but still counted as good | A copy that fails its SHA-256 check is dropped from the metadata, and the normal repair makes a new one. A repair never reads from the same bad copy twice |
| A folder written by 6 nodes and opened by fewer read past the end of an array | Ranks that do not exist have no power |
| With one node alive an upload succeeded with one copy | The write quorum depends on how the cluster is set up, not on how many nodes happen to be alive |
| Deleting while a node was down left its chunk files behind | Every node reports the chunks on its disk (`INVENTORY`) at start and when it comes back; the coordinator deletes the ones it does not know |

**Why the inventory:** the coordinator cannot know which `DELETE` a crashed node missed. Comparing the disk with the metadata covers every case (delete, overwrite, trimming, failed upload). It is only compared when no upload or repair is running, because their newest copies are not in the metadata yet.
**Limits:** damage is found when a copy is read. Two downloads in a row look at all three copies of a chunk; there is no background scan of files that nobody reads.
**Experiments:** E1 to E5 were measured before these fixes (commit 5755b19) and have not been repeated.

### D-042: The dashboard is drawn as a city, from real chunk places (2026-12-24)
The dashboard was rebuilt after the "ShardVault dashboard redesign" canvas: the planned cuts are dark blocks in the sky over each zone, every node is a house, every lit window is a stored chunk, and the files, copies, plan, log and totals are rooms below the street.
- **Real data only.** The canvas simulates a cluster; the dashboard shows the coordinator's data. `files` therefore also returns `chunk_ids` and `chunk_map` (which nodes hold each chunk). FastAPI passes both through unchanged. They are asked for only when the snapshot shows a new event, not every second.
- **Copies are replayed slowly.** A real copy takes a few hundredths of a second, too fast to see. Each finished copy (`repair_done`) is shown as a parcel for 1.6 s, at most three at a time and at most 12 per burst. The log, the counts and the totals are never delayed.
- **Countdowns** run in the browser between two snapshots (10 times per second).
- **"Restart simulation"** restarts crashed nodes, restores power, removes all cuts, and sets copying ahead to on with 30 s. It does not delete files.
- `src/world.ts` holds the counting and the wording without React and is tested with `npm test` (Node's own test runner, no new package).
- The font (Anek Latin) comes from Google Fonts; without internet the page uses Segoe UI.
