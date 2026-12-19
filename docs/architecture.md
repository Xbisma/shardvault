# Architecture

> Status: **design** (Phase 0). The sections are filled in as each phase is built.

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
| Bridge | thread in rank 0 | TCP server; turns dashboard requests into coordinator work items (queue). Makes no MPI calls itself |
| API | FastAPI (Python) | REST endpoints for the UI; talks to the bridge |
| UI | React (Vite) | Upload/download, node grid, crash node, add power cut, live status |

## Key constants (`core/include/shardvault/config.hpp`)

| Constant | Value | Why |
|---|---|---|
| Chunk size | 1 MB | small enough to parallelise, large enough to keep metadata small |
| Replication N | 3 | one copy per zone |
| Write quorum W | 2 | upload succeeds when 2 of 3 replicas acknowledge |
| Read quorum R | 2 | R + W > N, so every read overlaps the latest write |
| Heartbeat | every 1 s, timeout 3 s | the node is marked dead after 3 missed seconds |
| Power-cut lead time | 30 s (demo) | start re-replication 30 s before a scheduled cut |

## Data flow: upload (Phase 1)

1. API sends the file to the coordinator through the bridge.
2. Coordinator cuts it into 1 MB chunks and hashes them in parallel with **OpenMP**.
3. For each chunk it picks 3 live nodes, one in each zone, and sends `PUT_CHUNK` (MPI).
4. Nodes verify the hash, write to disk and reply `PUT_ACK`.
5. Once 2 or more ACKs arrive, the chunk is committed in metadata. The upload is done when all chunks are committed.

## Data flow: download (Phase 1)

The coordinator sends `GET_CHUNK` to 2 replicas. It uses the first reply whose SHA-256 matches and has the newest version. If a hash does not match, it tries the third replica and marks the bad copy for repair.

## Failure handling (Phase 2)

Nodes send `HEARTBEAT` every second. When a node has been silent for more than 3 s, the coordinator marks it **dead**.
For each chunk on the dead node it picks a source replica and a live target in a different zone if possible. It then sends `REPLICATE` to the source, which pushes the chunk to the target.

## Pre-emptive replication (Phase 3, the new contribution)

The dashboard enters scheduled cuts as `(zone, start, duration)`. At `start - lead_time` the coordinator marks the zone's nodes as **leaving**. For each chunk that would drop below 2 live copies, it re-replicates the chunk to nodes in zones that stay powered. At `start`, the zone's nodes are switched off (simulated). At `start + duration` they come back and are marked **alive**; extra replicas can be trimmed.

```mermaid
stateDiagram-v2
  [*] --> Alive
  Alive --> Leaving: scheduled cut − lead time
  Leaving --> Off: cut starts
  Alive --> Dead: no heartbeat for 3 s
  Off --> Alive: power restored
  Dead --> Alive: heartbeat resumes
```

## Simulation of crashes and power cuts

All 7 processes run on one machine. "Crash node" and "power cut" are commands from the coordinator: the affected node stops replying and stops sending heartbeats, but the process stays alive so it can be restored.
