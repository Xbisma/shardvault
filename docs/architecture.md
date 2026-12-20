# Architecture

> Status: Phases 1 to 4 are implemented (storage, failure handling, pre-emptive replication, bridge and dashboard).

## Overview

ShardVault is a distributed file store. One MPI coordinator and six MPI storage nodes run as
separate processes with no shared memory. A FastAPI + React dashboard drives it.

```mermaid
flowchart LR
  UI[React dashboard<br/>:5173] -- HTTP/JSON --> API[FastAPI<br/>:8000]
  API -- TCP newline-JSON<br/>127.0.0.1:7070 --> C
  subgraph MPI["mpiexec -n 7"]
    C[Rank 0<br/>Coordinator]
    subgraph A[Zone A · power line 1]
      N1[Rank 1] ; N2[Rank 2]
    end
    subgraph B[Zone B · power line 2]
      N3[Rank 3] ; N4[Rank 4]
    end
    subgraph Cz[Zone C · power line 3]
      N5[Rank 5] ; N6[Rank 6]
    end
    C <-- MPI messages --> N1 & N2 & N3 & N4 & N5 & N6
  end
```

## Components

| Component | Process | Responsibility |
|---|---|---|
| Coordinator | MPI rank 0 | Chunk metadata (file → chunks → replica nodes), placement, quorum, heartbeat monitor, repair, power-cut schedule, bridge socket |
| Storage node | MPI ranks 1–6 | Store and serve chunks on disk (`data/node_<rank>/`), verify SHA-256, send heartbeats, copy chunks on request |
| Bridge | threads in rank 0 | TCP server (`--bridge`); reads JSON lines into a queue. Makes no MPI calls; the main thread runs every request |
| API | FastAPI (Python) | REST endpoints for the UI; one persistent connection to the bridge; files go by local path |
| UI | React (Vite), plain CSS + SVG | Upload/download/delete, zone and node grid, crash node, power cuts, pre-copy switch, health, chart, events; polls `/snapshot` every 1 s |

## Key constants (`core/include/shardvault/config.hpp`)

| Constant | Value | Why |
|---|---|---|
| Chunk size | 1 MB | small enough to parallelise, large enough to keep metadata small |
| Replication N | 3 | one copy per zone |
| Write quorum W | 2 | upload succeeds when 2 of 3 replicas acknowledge |
| Read quorum R | 2 | R + W > N, so every read overlaps the latest write |
| Heartbeat | every 1 s, timeout 3 s | the node is marked dead after 3 missed seconds |
| Power-cut lead time | 30 s (default, `lead <s>`) | start re-replication 30 s before a scheduled cut |
| Trim grace | 10 s | extra copies are removed after this long without node changes or repairs |

## Data flow: upload (Phase 1)

1. API sends the file to the coordinator through the bridge.
2. Coordinator cuts it into 1 MB chunks and hashes them in parallel with **OpenMP**.
3. For each chunk it picks 3 live nodes, one in each zone, and sends `PUT_CHUNK` (MPI).
4. Nodes verify the hash, write to disk and reply `PUT_ACK`.
5. Once 2 or more ACKs arrive, the chunk is committed in metadata. The upload is done when all chunks are committed.

## Data flow: download (Phase 1)

The coordinator sends `GET_CHUNK` to 2 replicas. It uses the first reply whose SHA-256 matches. The hash is the chunk's id, so a matching copy is by construction the right content. If neither copy matches, it tries the other replicas. (Replacing a damaged copy by repair is not done yet; a re-upload overwrites it.)

## Failure handling (Phase 2, implemented)

Nodes send `HEARTBEAT` every second. When a node has been silent for more than 3 s, the coordinator
marks it **dead**; it is marked **alive** again at its next heartbeat.

The coordinator main thread is an **event loop** (`poll_events`): it drains heartbeats, runs the failure
detector, collects repair confirmations, starts new repairs and updates the metrics. Commands come
from a separate thread that only reads stdin into a queue (it never calls MPI). Long operations (`put`,
`get`, `selftest`) call `poll_events` while they wait, so failure detection and repairs continue during
transfers.

- **Timeouts:** every request waits at most 2 s for replies; a silent node is skipped. Reply ids are
  global, so a late answer can never be mistaken for the answer to a newer request.
- **Writes** use live nodes only (one per zone; extra nodes if zones are down) and need W=2 acks
  (or fewer if fewer copies were possible).
- **Reads** use live replicas only, ask 2 of them, and fall back to others. One live copy gives a
  *degraded* read. No live copy is an error.
- **Repair:** for every chunk with fewer live copies than `min(3, live nodes)`, the coordinator
  copies it from a live holder to a live node that does not have it, preferring a zone with no copy.
  Fewest copies first, 4 at a time. Repairs involving a node that dies are cancelled and retried at once.
- **Metrics:** chunk-seconds spent below 3 and below 2 live copies, repair counts, and the time from a
  failure until every chunk is repaired (the `recovered` event). All events go to `events.csv`.

Note on accuracy: `recovered` is evaluated on a 50 ms tick that runs inside `poll_events`. While the
coordinator is busy reading or hashing a big file the tick can be delayed, so recovery times measured
during heavy transfers can read a little long. In an idle system the error is about 50 ms.

## Pre-emptive replication (Phase 3, implemented)

The administrator enters scheduled cuts as `(zone, start, duration)` (`cut B in 15 for 20`, or `at HH:MM`).
The coordinator keeps the **world** and the **policy** apart (decision D-020):

- The **power simulator** (always on) executes the schedule: at `start` it sends the existing `CONTROL`
  crash message to every node of the zone, at `start + duration` the restore message. Nothing new on the node side.
- The **policy** (`precopy on`) also reads the schedule. At `start - lead_time` the zone's nodes become
  **LEAVING**: they still answer reads but no longer count as copies and receive no new writes. The unchanged
  repair engine, with `staying` in place of `alive`, copies every chunk to nodes that stay on until each chunk has
  `min(3, staying nodes)` copies there (`protected` event). At `start` the nodes are marked **OFF** at once. At
  `start + duration` they are restored and become ALIVE at their next heartbeat. After a 10 s quiet period the extra
  copies are removed (**trimming**, a new `DELETE` message).
- With `precopy off` the coordinator is blind: the nodes go silent, are declared DEAD 2 to 3 s later and repair
  starts only then (Phase 2 behaviour). This is the fair baseline for experiment E1.

```mermaid
stateDiagram-v2
  [*] --> Alive
  Alive --> Leaving: policy on, scheduled cut - lead time
  Leaving --> Off: cut starts (planned, known at once)
  Alive --> Dead: no heartbeat for 3 s (crash, or a cut the policy did not use)
  Off --> Alive: power restored, heartbeat arrives
  Dead --> Alive: heartbeat resumes
```

**One definition of "usable"** (`repair_planner.hpp` and the coordinator): `up` (alive or leaving), `staying`
(up and not leaving), `powered` (physical truth of the simulator). Copies on staying nodes are the ones that count;
writes and repair targets are staying nodes; reads prefer staying nodes and may use leaving ones; a repair source
may be a leaving node (this saves a chunk whose copies are all in zones about to go dark).

**Metrics use the physical state** (`powered`), not the failure detector's belief, so the 3 s that a blind
coordinator spends not knowing are counted: *at-risk chunk-seconds* (fewer than 2 powered copies, the headline
number of E1) and *unavailable chunk-seconds* (0 powered copies, should be 0). `cuttest` adds a probe that reads a
small file every second and records ok / degraded / timeouts / failed and the latency.

## Bridge and dashboard (Phase 4, implemented)

```mermaid
sequenceDiagram
  participant B as Browser (React)
  participant A as FastAPI :8000
  participant T as Bridge threads (rank 0)
  participant M as Coordinator main thread (rank 0)
  participant N as Storage nodes (MPI)
  B->>A: GET /api/snapshot (every 1 s)
  A->>T: {"id":7,"op":"snapshot"}
  T->>M: queue
  M-->>T: reply (state of nodes, cuts, health)
  T-->>A: {"id":7,"ok":true,...}
  A-->>B: JSON
  B->>A: POST /api/files (upload)
  A->>T: put {path}
  Note over M,N: heavy op: runs in the main loop, calls poll_events while it waits
  B->>A: GET /api/snapshot
  M-->>A: quick op answered inside poll_events, during the upload
```

- The **bridge threads** (accept + one reader per connection) only handle sockets and a queue, so `MPI_THREAD_FUNNELED` holds. The **main
  thread** runs the requests and writes the replies. *Quick* operations are answered inside `poll_events`, which `put` and `get` already call
  while they wait, so the dashboard keeps updating during a 256 MB upload. *Heavy* operations (`put`, `get`, `delete`, `shutdown`) run one
  at a time, in order (D-027).
- **Delete** (`rm`): the file is removed from the metadata, chunks no other file uses are forgotten and their holders that are up get a `DELETE`.
- With `--bridge`, the end of stdin does not stop the coordinator (D-032), so it can run in the background of a demo.
- The dashboard has no state of its own except the chart history (last 2 minutes, kept in the browser, D-031).

## Simulation of crashes and power cuts

All 7 processes run on one machine. "Crash node" and "power cut" are commands from the coordinator: the affected node stops replying and stops sending heartbeats, but the process stays alive so it can be restored.
