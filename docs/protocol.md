# Protocol

> Status: Phase 1, 2 and 3 MPI messages and the Phase 4 bridge and REST API are **implemented**. This file is updated
> in the same commit as any protocol change.

## 1. MPI messages (coordinator ↔ storage nodes)

> Implemented in `core/include/shardvault/protocol.hpp`.

All traffic uses `MPI_COMM_WORLD`. The **tag** identifies the message type. Every message is one
`MPI_BYTE` message laid out as `[MsgHeader, 80 bytes][payload]`.

```cpp
struct MsgHeader {
  char     hash[64];   // chunk id = SHA-256 (hex) of the chunk bytes, not null-terminated
  uint32_t size;       // payload bytes after the header
  int32_t  status;     // 0 ok, 1 not found, 2 hash mismatch, 3 I/O error (replies only)
  uint32_t seq;        // request id chosen by the coordinator; echoed in the reply
  uint32_t reserved;
};
```

| Tag | Value | Direction | Content | Phase |
|---|---|---|---|---|
| `PUT_CHUNK` | 1 | C → N | header + chunk bytes | 1 ✅ |
| `PUT_ACK` | 2 | N → C | header only; `status` tells if it was stored | 1 ✅ |
| `GET_CHUNK` | 3 | C → N | header only (hash) | 1 ✅ |
| `CHUNK_DATA` | 4 | N → C | header + bytes, or `status = 1` and no bytes | 1 ✅ |
| `DELETE` | 5 | C → N | header only (hash); the node deletes the chunk file, **no reply** | 3 ✅ |
| `HEARTBEAT` | 6 | N → C | header only (hash field unused), every 1 s | 2 ✅ |
| `REPLICATE` | 7 | C → N(source) | header: chunk hash, `seq`, `reserved` = target rank | 2 ✅ |
| `REPLICA_PUSH` | 8 | N(source) → N(target) | header + chunk bytes | 2 ✅ |
| `SHUTDOWN` | 9 | C → N | empty | 1 ✅ |
| `CONTROL` | 10 | C → N | header only; `status` = 1 crash, 2 restore | 2 ✅ |
| `REPLICA_ACK` | 11 | N → C | header only; `status` 0 = copy stored on the target, else failed | 2 ✅ |
| `INVENTORY` | 12 | N → C | header + ids (64 characters each) of all chunks on the node's disk; sent once at start and at every restore | D-041 ✅ |
| power cut / power back | | C → N | the same `CONTROL` crash / restore: a power cut is a crash that was scheduled, so nodes have no new behaviour | 3 ✅ |

Rules:
- Only the coordinator's **main thread** calls MPI (`MPI_THREAD_FUNNELED`).
- `seq` is a **global request id** (a counter in the coordinator, echoed in the reply). A batch uses
  the range `[base, base + n)`. A reply whose `seq` is outside the current range belongs to an older
  request (for example from a node that was too slow) and is dropped. It also lets the coordinator
  match replies when two chunks have the same hash or replies arrive in any order.
- Variable-size messages are received with `MPI_Probe` + `MPI_Get_count` (`recv_message()`).
- A node re-computes the SHA-256 of a `PUT_CHUNK` payload and refuses it (`status = 2`) if it
  does not match the header hash.
- Storage nodes poll with `MPI_Iprobe` instead of a blocking probe, because MS-MPI busy-waits and
  idle nodes would otherwise use 100% CPU. They sleep 100 µs only when nothing is in flight; while a
  non-blocking send is pending they keep calling MPI so it makes progress.
- **All node sends are non-blocking** (`MPI_Isend`), so two nodes pushing chunks to each other for
  repairs cannot deadlock.
- A node in the **crashed** state still receives messages (so senders never block) but ignores
  everything except `CONTROL` and `SHUTDOWN`, and sends no heartbeats. A power cut puts all nodes of
  a zone in this state; power returning restores them.
- Messages from the coordinator to one node arrive in order, so a `DELETE` followed by a new
  `PUT_CHUNK` of the same chunk cannot be reordered.
- A heartbeat that arrives from a node whose zone has no power is dropped by the coordinator (it was
  in flight when the power went and must not revive the node).

### Upload (PUT) sequence, per batch of up to 32 chunks
1. Coordinator reads the batch and hashes it with OpenMP.
2. For each chunk it picks **live** nodes (`place_chunk`): one per zone, and if some zones are down,
   extra live nodes so that the chunk still gets `min(3, live nodes)` copies. It `MPI_Isend`s
   `PUT_CHUNK` to each.
3. It receives `PUT_ACK`s. If nothing arrives for `kRequestTimeoutMs` (2 s) the missing copies are
   counted as failed.
4. A chunk is **committed** when at least W = 2 acks have `status = 0` (W = 1 only with `--replicas 1` or a
   cluster of one storage node; nodes that are down do not lower it); the nodes
   that acknowledged become the chunk's replica list. If any chunk cannot reach its quorum the
   upload is aborted and nothing is added to the metadata.

### Download (GET) sequence, per batch
1. For each chunk the coordinator asks `R = 2` of its **live** replicas (starting point rotates). A
   chunk with only one live copy is read from it and counted as *degraded*. A chunk with no live
   copy makes the download fail with a clear error.
2. It receives all replies (a node silent for 2 s is skipped) and verifies every copy with SHA-256
   (OpenMP).
3. It uses the first valid copy. If none of the asked copies is valid, it asks the other live
   replicas one by one. If no copy is valid, the download fails.

### Failure detection
Each node sends `HEARTBEAT` every 1 s. The coordinator (`HealthTracker`) marks a node **dead** when it
has been silent for **more than 3 s** (so 3 s after its last heartbeat), and **alive** again at its next
heartbeat. Nodes do not all send at the same instant, so several nodes that fail together are declared
dead up to 1 s apart.

### Repair (re-replication) sequence
1. The coordinator wants every chunk to have `min(3, live nodes)` live copies. Chunks with fewer
   (but at least one) are queued, fewest live copies first (`repair_planner.hpp`).
2. It picks a **target**: a live node that does not hold the chunk, preferring a zone that has no live
   copy, then the least-loaded node. It picks a **source**: a live holder, rotating.
3. `REPLICATE` goes to the source with the target rank in `reserved`. The source reads the chunk and sends
   `REPLICA_PUSH` straight to the target. The target re-verifies the SHA-256, stores it and sends
   `REPLICA_ACK` to the coordinator. If the source has no copy it sends the `REPLICA_ACK` (failed)
   itself.
4. At most 4 repairs run at once. A repair with no answer after 5 s, or with `status != 0`, is retried
   (rotating the source, at most 3 attempts until the cluster state changes).
5. When a node is declared dead, repairs that use it as source or target are **cancelled at once**
   and retried with live nodes (no waiting for the 5 s timeout).
6. A node that comes back keeps its chunks, and they count as copies again. Chunks can then have more
   than 3 copies; extra copies are not removed yet.

### Power zones and the load-shedding schedule (Phase 3)
Two separate parts (decision D-020):
- **The world (always runs).** `Schedule` holds `PowerCut {id, zone, start, duration}` in wall-clock
  seconds. At `start` the coordinator sends `CONTROL` crash to every node of the zone; at
  `start + duration` it sends `CONTROL` restore.
- **The policy (`precopy on`, the default).** With the policy on, the coordinator also reads the
  schedule. With `precopy off` it ignores it and finds out through missing heartbeats, as in Phase 2.

Node states as the coordinator shows them (`nodes`):

| State | Meaning | Counts as a copy for the future | Can serve reads now |
|---|---|---|---|
| ALIVE | heartbeats arrive | yes | yes |
| LEAVING | its zone loses power within the lead time (policy on) | no | yes |
| OFF | its zone has no power (policy on: known at once, no 3 s wait, no `node_dead`) | no | no |
| DEAD | silent for more than 3 s (a crash, or a cut seen by the failure detector) | no | no |

Three definitions are used everywhere (placement, reads, repair, trimming, metrics):
`up` = can answer now (ALIVE or LEAVING); `staying` = up and not leaving: **only copies on staying nodes
count, and only staying nodes receive new copies** (uploads and repairs); `powered` = the simulator's
physical truth (used by the metrics only). Reads prefer staying replicas and use a leaving one only after them.
A repair source is a staying holder if there is one, otherwise a leaving holder.

**Pre-emptive replication.** From `start - lead` the zone's nodes are LEAVING. The repair engine (unchanged
rules, new definitions) makes sure every chunk has `min(3, staying nodes)` copies on staying nodes (with B and
C leaving: 2 copies, in zone A). When that is true the coordinator logs `protected` with the time it took. If a
cut starts first, it logs `unprotected_at_cut` with the number of chunks still unprotected. At `start` the nodes
are switched off and marked OFF at once (`HealthTracker::set_dead`); at `start + duration` they are restored
and the next heartbeat makes them ALIVE.

**Trimming (closes D-017).** After `kTrimGraceSec = 10` s with no node state change, no repair in flight, no
node LEAVING and no put/get running, every chunk with more than `desired = min(3, staying nodes)` staying copies
loses the surplus: a node in a zone that holds more than one copy first, the most loaded first, never below
`desired`, never the last copy of a zone while another choice exists. The node is removed from the metadata first,
then it gets a `DELETE`. A lost `DELETE` leaves a stray file until the node sends its next `INVENTORY`.

`<data-dir>/schedule.json`: `{"next_id": 3, "cuts": [{"id": 1, "zone": 1, "start": 1797720021.5, "duration": 20.0}]}`
(zone 0 = A, start in seconds since 1970). It is written after every `cut` / `uncut` / `power` and read at start-up,
so a cut that is running when the coordinator restarts is applied again (the zone is still off). Cuts that are
already over are forgotten at start-up. Cuts are real physical events and are never rejected; if the schedule
leaves **no** zone powered at some moment the command prints a warning.

### Metadata (`<data-dir>/metadata.json`, format 2)
```json
{"format": 2,
 "files":  {"report.pdf": {"size": 3145728, "version": 1, "chunks": ["ba78...", "e3b0..."]}},
 "chunks": {"ba78...": {"size": 1048576, "replicas": [1, 3, 5]}}}
```
`files` lists chunk ids in order; `chunks` is the table of unique chunks with the nodes that hold a copy
(including nodes that are currently dead, because their copy is still on disk). Written atomically
(temp file + rename) after every upload and after repairs. Phase 1 files (replicas stored inside each
file entry) are still read and converted.

### Event log (`<data-dir>/events.csv`)
`time_s,event,node,detail`, appended by the coordinator (time is seconds since it started). Events:
`coordinator_start`, `crash_cmd`, `restore_cmd`, `node_dead`, `node_alive`, `repair_start`, `repair_done`
(with `seconds=`), `repair_failed`, `repair_cancelled`, `recovered` (with `seconds=` since the failure),
`coordinator_stop`. Phase 5b adds `coordinator_stall` (`gap=`, `heartbeats_waiting=`: the coordinator did not look for messages for longer than 1.5 s, so the nodes got a fresh heartbeat timeout, and this many heartbeats were already queued when it woke up; D-037) and `upload_discarded` (`copies_removed=`: a failed upload deleted its stray copies; D-038); `node_dead` now carries `silent=` (age of the last heartbeat) and `poll_gap=`. Phase 4 adds `file_deleted` (`name=`, `chunks_freed=`) and `bridge_start` (`port=`). The dashboard redesign adds `file_stored` (`name=`, `chunks=`) and `file_downloaded` (`name=`; downloads through the bridge only). Phase 3 adds: `cut_scheduled`, `cut_removed`, `precopy_on`, `precopy_off`, `node_leaving`
(`lead=`), `power_off` (`zone=`, `unprotected=`: chunks with fewer than 3 copies outside the dark zones at that moment; also counted when pre-copy is off), `power_on` (`zone=`), `protected` (`seconds=` since the lead window started),
`unprotected_at_cut` (`chunks=`), `trim` (node = the node that lost the copy, detail = chunk id), `trim_done`
(`copies=`). The dashboard (Phase 4) and the experiments (Phase 5) read this file.

### Chunk files
`<data-dir>/node_<rank>/<sha256>.chunk`, written to a `.tmp` file first and then renamed.

## 1b. Command line (Phase 1 shell, replaced by the bridge in Phase 4)

```
mpiexec -n 7 build\shardvault.exe [--data-dir DIR] [--threads N] [--replicas N] [command]
  put <path> [name]    store a file          get <name> <out>   download
  ls                   list files            status             per-node chunk counts
  nodes                node states and last heartbeat            health   live-copy histogram, repairs, metrics
  crash <rank>         simulate a node failure                   restore <rank>   bring it back
  cut <A|B|C> in <s> for <s>   schedule a power cut (also: at HH:MM)       cuts   the schedule with countdowns
  uncut <id>           remove a cut (a running cut ends now)                   lead [s]   lead time (default 30)
  precopy [on|off]     copy before a cut, or ignore the schedule               power <A|B|C> off|on   immediate cut
  wait <seconds>       keep running (heartbeats, repairs)
  selftest [MB]        upload/download/corruption check          faulttest [MB]   crash/repair scenarios
  cuttest <on|off> [MB] [cut_s] [lead_s]  one blackout of B and C (default 48 MB, 10 s, 6 s); the cut starts
                       lead_s + 10 s after it is scheduled; one SAMPLE line per second, one RESULT line (Phase 5)
  bench [MB] [runs]    upload, download + compare, disk use, delete; one RESULT line per run (Phase 5, E3/E4)
  recoverytest [MB] [rank]  crash a node, time detection and repair; one RESULT line (Phase 5, E5)
                       (no command = interactive shell)
  rm <name>            delete a file (chunks no other file uses are freed, Phase 4)
  --script <file>      run the commands in a file, one per line, '#' starts a comment
  --replicas N         copies per chunk, 1 to 3 (default 3; W and R become min(2, N)). For experiments,
                       on a fresh --data-dir (Phase 5, D-033)
  --bridge [port]      also serve the dashboard bridge on 127.0.0.1:port (default 7070); the end of stdin
                       then does not stop the coordinator, `quit` or the bridge op `shutdown` does
```
Exit code is 0 on success and 1 on failure, so scripts and tests can rely on it.

## 2. Bridge (FastAPI ↔ coordinator), Phase 4

> Implemented in `core/include/shardvault/bridge.hpp` and `core/src/bridge.cpp` (sockets), `Coordinator::handle_request` (operations).

Start: `mpiexec -n 7 build\shardvault.exe --bridge [port]`. TCP on **127.0.0.1** (default port 7070, no authentication, D-029),
one JSON object per line (newline-delimited, at most 64 KB per line). Request and reply carry the same `id` (any JSON value; replies
can come back **out of order**). A reply is `{"id": n, "ok": true, ...}` or `{"id": n, "ok": false, "error": "text", "code": "bad_request" | "not_found"}`.
A line that is not a JSON object gets `{"id": null, "ok": false, "error": "malformed JSON request"}`.

Threads: the bridge has an accept thread and one reader thread per connection. They only read sockets, parse lines and fill a queue;
they **never call MPI**. The coordinator's main thread takes requests from the queue, runs them and writes the reply (D-027):
- **quick** operations (`snapshot`, `files`, `events`, `crash`, `restore`, `cut_add`, `cut_remove`, `power`, `precopy`, `lead`) are answered
  in `poll_events`, so also while a long `put` or `get` is running;
- **heavy** operations (`put`, `get`, `delete`, `shutdown`) wait in a queue and run one at a time from the main loop.

| op | arguments | reply (besides `id`, `ok`) |
|---|---|---|
| `snapshot` | | `time`, `wall`, `precopy`, `lead`, `nodes[]` (`rank`, `zone`, `state` alive/leaving/off/dead, `heartbeat_age`, `chunks`, `mb`, `crashed`, `power_off`), `zones[]` (`zone`, `powered`, `lead_window`, `cut` {`id`, `starts_in`, `ends_in`} or null), `cuts[]` (`id`, `zone`, `start`, `duration`, `status` scheduled/lead/off/done, `lead_starts_in`, `starts_in`, `ends_in`), `health` (`nodes_up`, `nodes_staying`, `desired_copies`, `histogram` {full,two,one,zero}, `repairs`, `below_target`, `protection` {state,seconds,unprotected}, `precopied`, `last_cut_unprotected`, `trimmed`, `chunk_seconds`, `last_recovery`), `counts`, `last_event_id` |
| `files` | | `files[]` (`name`, `size`, `chunks` = how many, `version`, `chunk_ids[]` in file order), `chunk_map[]` (`id`, `size`, `nodes[]` = ranks that hold a copy, also when they are down). Ids are the first 8 characters of the hash, as in the events |
| `events` | `since` (event id, default 0) | `events[]` (`id`, `time`, `event`, `node`, `detail`): the last 500 events, same names as `events.csv` |
| `put` | `path`, `name` (default: file name) | `name`, `size`, `chunks`, `version`, `seconds`, `mb_per_s` |
| `get` | `name`, `out` (path to write) | `size`, `seconds`, `bad_replicas`, `timeouts`, `degraded`; `not_found` if the file is unknown |
| `delete` | `name` | `chunks_freed`; `not_found` if unknown |
| `crash`, `restore` | `rank` (1 to 6) | |
| `cut_add` | `zone` ("A".."C"), `in_s` **or** `at` ("HH:MM"), `duration_s` (> 0) | `cut_id`, `warning` if some moment leaves no zone powered |
| `cut_remove` | `cut_id` | `not_found` if unknown |
| `power` | `zone`, `on` (bool) | `cut_id` / `ended`, `warning` |
| `precopy` | `on` (bool) | `precopy` |
| `lead` | `seconds` (>= 0) | `lead` |
| `shutdown` | | stops the coordinator cleanly (exit code 0) |

**Files move by local path, not through the socket** (D-028): FastAPI saves an upload to a temp file and sends its path in `put`;
for a download it picks a temp path for `get` to write. So the API and the coordinator must run on the same machine.
`delete` follows D-030: the metadata changes first, then every holder that is up gets a `DELETE`; chunks that another file also uses stay.

## 3. REST API (UI ↔ FastAPI), Phase 4

FastAPI (`dashboard/backend/app/`) keeps one persistent connection to the bridge and reconnects by itself. Mapping of errors:
coordinator unreachable → **503**, no answer in time → **504**, `not_found` → **404**, other refusals → **400**, invalid input
(zone, rank, duration, name) → **422**, rejected before it reaches the coordinator. The dev server of the UI forwards `/api/*` to port 8000.

| Method | Path | Purpose |
|---|---|---|
| GET | `/health` | `{"status":"ok","service":..., "coordinator": true/false}` |
| GET | `/snapshot` | everything the dashboard draws, in one call (polled every 1 s) |
| GET | `/nodes` · `/metrics` | node and zone states · health numbers |
| GET | `/events?since=n` | events newer than id `n` |
| GET | `/files` | stored files, and which nodes hold each chunk |
| POST | `/files` | upload (multipart field `file`, streamed to disk 1 MB at a time) |
| GET | `/files/{name}` | download |
| DELETE | `/files/{name}` | delete |
| POST | `/nodes/{rank}/crash` · `/restore` | simulate a crash (rank 1 to 6) |
| GET · POST | `/power-cuts` | list · add `{zone, in_s \| at, duration_s}` |
| DELETE | `/power-cuts/{id}` | remove a cut (a running cut ends now) |
| POST | `/zones/{zone}/power` | `{on: false}` cuts the zone now, `{on: true}` restores it |
| PUT | `/settings` | `{precopy?: bool, lead_s?: number}` |

### Experiment output lines (Phase 5)
Experiment commands print machine-readable lines; `scripts\experiments.ps1` parses them into CSV.
- `RESULT k=v k=v ...` (one per run). Keys: `cuttest`: mode, chunks, at_risk_chunk_s, unavail_chunk_s, under3_chunk_s,
  probes, probes_ok, probe_degraded, probe_timeouts, probe_failed, lat_avg_ms, lat_max_ms, precopy_copies, precopy_mb,
  repair_copies, trimmed, protected_s, unprotected_at_cut, mb, cut_s, lead_s, start_s. `bench`: run, nodes, replicas,
  threads, mb, ok, put_s, put_mbps, hash_s, get_s, get_mbps, disk_mb. `recoverytest`: mb, rank, chunks_on_node,
  mb_on_node, detect_s, repair_s, total_s, copies_made, repairs_failed, repair_mbps.
  `sv_bench hash`: threads, mb, reps, min_s, mean_s, max_s, mbps, digests_ok.
- `SAMPLE t=<s from the cut start> c0= c1= c2= c3=` (cuttest, once per second): chunks by number of copies on
  physically powered nodes (c3 = 3 or more). The loop also runs the probe reads, so samples pause while a read waits
  for a timeout (up to 2 s).
- `max_poll_gap_s=` (bench, cuttest, recoverytest `RESULT` lines): the longest pause of the coordinator between two looks at its messages during the measured part. Normal: below 0.4 s. `stalls=` (cuttest) counts gaps above 1.5 s.
