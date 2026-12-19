# Protocol

> Status: **draft** (Phase 0). Message layouts are fixed when each phase is implemented,
> and this file is updated in the same commit.

## 1. MPI messages (coordinator ↔ storage nodes)

All traffic uses `MPI_COMM_WORLD`. The **tag** identifies the message type.

| Tag | Direction | Payload (planned) | Phase |
|---|---|---|---|
| `PUT_CHUNK` | C → N | header (chunk id, version, sha256) + chunk bytes | 1 |
| `PUT_ACK` | N → C | chunk id, ok/error | 1 |
| `GET_CHUNK` | C → N | chunk id | 1 |
| `CHUNK_DATA` | N → C | header + chunk bytes (or not-found) | 1 |
| `DELETE` | C → N | chunk id | 1 |
| `HEARTBEAT` | N → C | rank, chunk count, used bytes | 2 |
| `REPLICATE` | C → N(src) | chunk id, target rank | 2 |
| `REPLICA_PUSH` | N(src) → N(dst) | header + chunk bytes | 2 |
| `CONTROL` | C → N | crash / restore / power-off / power-on | 2–3 |
| `SHUTDOWN` | C → N | — | 1 |

Rules:
- Only the coordinator's **main thread** calls MPI (`MPI_THREAD_FUNNELED`).
- Chunk payloads are sent as `MPI_BYTE`, with a fixed-size header struct before the data.
- Receives use `MPI_Iprobe`/`MPI_Probe` + `MPI_Get_count`, so variable sizes can be handled.

## 2. Bridge (FastAPI ↔ coordinator)

TCP on `127.0.0.1:7070`, one JSON object per line (newline-delimited). Request → response.

```json
{"id": 1, "op": "status"}
{"id": 1, "ok": true, "nodes": [{"rank": 1, "zone": "A", "state": "alive", "chunks": 12}]}
```

Planned operations: `status`, `put_file`, `get_file`, `list_files`, `delete_file`,
`crash_node`, `restore_node`, `add_power_cut`, `list_power_cuts`, `metrics`.

## 3. REST API (UI ↔ FastAPI)

| Method | Path | Purpose | Phase |
|---|---|---|---|
| GET | `/health` | liveness check ✅ | 0 |
| GET | `/nodes` | node states and zones | 4 |
| GET | `/files` | stored files | 4 |
| POST | `/files` | upload (multipart) | 4 |
| GET | `/files/{name}` | download | 4 |
| POST | `/nodes/{rank}/crash` · `/restore` | simulate a crash | 4 |
| POST | `/power-cuts` | add a scheduled cut `{zone, start, duration_s}` | 4 |
| GET | `/metrics` | replication health for the charts | 4 |
