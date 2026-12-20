# Phase 2 Plan: heartbeats, failure detection, automatic repair

Status: **implemented** (2026-12-20). Differences from this plan are listed in `docs/progress-log.md` and decisions D-012 to D-019.

## Goal
When a storage node stops responding, the system notices within about 3 seconds, keeps serving
uploads and downloads, and re-creates the lost copies on healthy nodes without human help.
This is the "reactive" baseline that Phase 3 (copy *before* the power cut) is compared against in
experiment E1, so it must also **measure** how long chunks stay under-replicated.

## What you will be able to do afterwards
```
sv> put report.pdf
sv> crash 3                 # node 3 stops answering and stops sending heartbeats
sv> nodes                   # after ~3 s node 3 shows DEAD
sv> health                  # chunks with 3 / 2 / 1 / 0 live copies, repair queue
sv> get report.pdf copy.pdf # still works while the node is down
sv> put other.pdf           # uploads still succeed (2 copies, W=2)
sv> health                  # a few seconds later: every chunk is back to 3 copies
sv> restore 3               # node 3 comes back and is ALIVE again
```

## Design

### 1. Node states
`ALIVE` -> `DEAD` (no heartbeat for 3 s) -> `ALIVE` (heartbeats resume). `crash` and `restore` are
simulated: the process keeps running, but while crashed it ignores every request and sends no
heartbeat (decision D-006). Phase 3 adds `LEAVING` and `OFF` for power cuts.

### 2. Heartbeats
- Each node sends a small `HEARTBEAT` message to the coordinator every 1 s (rank, chunk count).
  The node loop already wakes every 100 µs, so no extra thread is needed.
- The coordinator records the arrival time per node. A node silent for more than 3 s is `DEAD`.
- The check lives in a small class, `HealthTracker`, that takes the clock as a parameter, so it
  can be unit-tested without MPI or real waiting.

### 3. Event pump in the coordinator
Today the coordinator blocks on keyboard input, so it could not notice a dead node. Change:
- A **reader thread** only reads stdin lines into a thread-safe queue. It never calls MPI
  (we use `MPI_THREAD_FUNNELED`). Phase 4 reuses this queue for the dashboard bridge.
- The main thread loops: take a command if one is queued, otherwise `poll_events()`.
- `poll_events()` drains heartbeats, marks nodes dead or alive, advances repairs, and updates
  the metrics. Long operations (`put`, `get`, `selftest`) also call it while they wait, so
  repairs continue during a download.

### 4. Timeouts instead of waiting forever (fixes the Phase 1 limitation, D-009)
- Every request waits at most `kRequestTimeoutMs = 2000` for its reply, then counts that node as
  failed for this request.
- Request ids become a global counter instead of the position in a batch, so a **late** reply
  from a slow or crashed node cannot be mistaken for the answer to a newer request. Stale
  replies are dropped.
- Placement only uses `ALIVE` nodes. If a zone has no live node it is skipped, so a chunk may get 2
  copies; W=2 still succeeds.
- Reads ask `min(R, live replicas)` nodes. A read served from a single live copy is reported as
  **degraded**.

### 5. Repair (re-replication)
- When a node becomes `DEAD`, every chunk that listed it as a replica loses one live copy.
- A repair queue is ordered by "fewest live copies first". For each chunk it picks a **source**
  (a live replica) and a **target**: a live node that does not hold the chunk, preferring a zone
  that has no copy yet. If every zone already has a copy, or fewer than 3 zones are alive, it
  falls back to a different node in the same zone.
- New messages: `REPLICATE` (coordinator -> source: "send chunk X to node T"), `REPLICA_PUSH`
  (source -> target: header + bytes), `REPLICA_ACK` (target -> coordinator).
  The target re-verifies the SHA-256 before storing, like a normal upload.
- At most 4 repairs run at the same time (`kMaxConcurrentRepairs`), so repairs do not starve
  normal traffic.
- Nodes use non-blocking sends (`MPI_Isend`) and poll for completion in their loop. Otherwise
  two nodes pushing to each other at the same moment could deadlock on the large messages.
- A node that comes back (`restore`) keeps the chunks on its disk, and the coordinator counts them as
  replicas again. A chunk can then have 4 copies; trimming extra copies is left for Phase 3.

### 6. Metrics and event log (needed for experiments E1 and E5)
- `health` command: number of chunks with 3, 2, 1 and 0 live copies, repair queue length, and
  the running total of **under-replicated chunk-seconds** (a chunk with fewer than 3 live copies
  accumulates time; with fewer than 2 it also accumulates "at risk" time).
- Every state change is appended with a timestamp to `<data-dir>/events.csv`
  (`time_s,event,node,detail`), for example `12.43,node_dead,3,`. Phase 4 shows these on
  the dashboard, and Phase 5 turns them into the plots.

### 7. New shell commands
`crash <rank>`, `restore <rank>`, `nodes` (state, zone, chunks, last heartbeat age),
`health`, `faulttest` (automated scenario, below).

## Files
| File | Change |
|---|---|
| `core/include/shardvault/protocol.hpp` | new tags `HEARTBEAT`, `REPLICATE`, `REPLICA_PUSH`, `REPLICA_ACK`, `CONTROL`; request-id type |
| `core/include/shardvault/config.hpp` | `kRequestTimeoutMs`, `kMaxConcurrentRepairs` |
| `core/include/shardvault/health_tracker.hpp` (new) | heartbeat bookkeeping with an injectable clock |
| `core/include/shardvault/repair_planner.hpp` (new) | pure functions: choose source/target, order the queue |
| `core/src/storage_node.cpp` | heartbeats, crash/restore state, `REPLICATE` handling, non-blocking sends |
| `core/src/coordinator.cpp` (+ `.hpp`) | reader thread + event pump, timeouts, alive-only placement, repair engine, metrics, new commands |
| `core/tests/test_health_tracker.cpp`, `test_repair_planner.cpp` (new) | unit tests, no MPI needed |
| `scripts/test.ps1` | also runs `faulttest` |
| `docs/` | protocol, architecture, decisions D-012+, testing, progress log, team phase table |

## Tests (all automatic; `scripts\test.ps1` runs them)
**Unit tests (no MPI):**
- Heartbeat at 2.9 s silence = alive, 3.1 s = dead; a later heartbeat revives the node.
- Repair planner: never picks the source as the target, never picks a node that already holds
  the chunk, prefers a new zone, falls back to the same zone, serves "fewest copies first".

**`faulttest` scenario (7 processes):**
1. Upload 32 MB; all chunks have 3 copies in 3 zones.
2. Crash node 3. Check it is declared dead after 3 to 4.5 s, not earlier.
3. While it is down: download is byte-identical (degraded or normal), and a new upload succeeds.
4. Wait for repair: every chunk is back to 3 live copies; record the recovery time.
5. Restore node 3: it becomes alive again, nothing is lost.
6. Crash 2 nodes in different zones, repeat checks. Then crash all of zones B and C (4 nodes): the
   data is still readable from zone A, which holds 2 copies of every chunk after repair.
7. Late reply test: crash a node *during* an upload; the upload still completes within about
   the request timeout and the data is correct.

## Order of work (checkpoints)
1. Protocol additions, config constants, `HealthTracker` + unit tests. **Checkpoint: ctest green.**
2. Node side: heartbeats, crash/restore, `REPLICATE`, non-blocking sends.
3. Coordinator event pump with the stdin reader thread; `crash`, `restore`, `nodes`.
   **Checkpoint: you can see a node go DEAD and ALIVE by hand.**
4. Timeouts and global request ids in `put` and `get`. **Checkpoint: Phase 1 selftest still passes.**
5. Repair planner + repair engine + `health` metrics + `events.csv`.
6. `faulttest`, wire it into `scripts/test.ps1`.
7. Documentation, then I give you the review and git steps as in Phase 1.

## Risks
| Risk | How it is handled |
|---|---|
| MS-MPI deadlock when nodes send large messages to each other | non-blocking sends; tested explicitly by repairing many chunks at once |
| A late reply mixes up with a new request | global request ids; stale replies dropped; covered by scenario step 7 |
| Interactive shell does not receive keyboard input through `mpiexec` | already works when stdin is piped; I will test it with a real console, and `crash`/`faulttest` can also be given as one-shot commands |
| Timing tests are flaky on a loaded laptop | generous bounds (3 to 4.5 s), and the tracker logic is unit-tested with a fake clock |

## Decisions I will record (tell me if you disagree with any)
- Detection is 3 s of silence, heartbeats every 1 s (from your project idea).
- Request timeout 2 s; at most 4 repairs at once.
- A restored node's old chunks count again; extra copies are not trimmed until Phase 3.
- Chunks that lose **all** copies cannot be repaired; they are reported as `LOST` in `health`.

## Out of scope for this phase
Delete command and garbage collection, the load-shedding schedule (Phase 3), the dashboard
and the TCP bridge (Phase 4), the benchmark runs (Phase 5).
