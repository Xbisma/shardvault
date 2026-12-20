# Phase 4 Plan: TCP bridge, FastAPI API, React dashboard

Status: **implemented** (2026-12-20). Differences from this plan are listed in `docs/progress-log.md` and decisions D-027 to D-032.

## Context
Phases 1 to 3 work only from the `sv>` shell. Phase 4 makes ShardVault usable and demonstrable from a browser:
upload, download and delete files, watch the 6 nodes and 3 zones change state live, crash and restore
nodes, add power cuts, and switch the pre-copy feature on and off. Phase 3 left the bridge, the REST API
and the dashboard as the next step (progress log). The dashboard needs `cut`, `cuts`, `uncut`,
`precopy`, `lead` and the node states.

Your choices: **file delete is included**, **plain CSS + hand-drawn SVG charts** (no new UI dependencies),
**the browser polls every 1 s** (no WebSocket).

Start point: merge the Phase 3 PR first, then branch `feat/ui-phase4-dashboard` from `main`.

## What you will be able to do afterwards
```powershell
.\scripts\start_dashboard.ps1     # cluster with bridge + FastAPI + Vite in 3 windows, opens the browser
```
- A grid of zones A, B and C with 2 node cards each. Each card shows its state (ALIVE green, LEAVING amber,
  OFF grey, DEAD red), heartbeat age, chunks and MB, and a Crash or Restore button. Each zone has a
  Power off/on button and shows a countdown when a cut is scheduled.
- A schedule panel to add a cut (zone, "in N s" or "at HH:MM", duration). It lists the cuts with live
  countdowns (scheduled, lead window, power off, done) and lets you remove one.
- A pre-copy on/off switch and a lead-time field.
- A files panel to upload (with a progress bar), list, download and delete files.
- A health panel showing the copies histogram (3+/2/1/0), repairs, protection status, MB pre-copied,
  copies trimmed, and the at-risk and unavailable chunk-seconds.
- A live SVG chart of the copies histogram over the last 2 minutes. During a blackout you can watch
  chunks drop to 2 copies without pre-copy, and stay at 2+ with it.
- A live event feed (node_dead, protected, trim and the other events).
- The `sv>` shell keeps working in the cluster window, next to the dashboard.

## Design

### 1. Bridge in the coordinator (C++, Winsock, `127.0.0.1:7070`)
- Start: `mpiexec -n 7 build\shardvault.exe --bridge [port]` (default 7070). Without `--bridge`,
  nothing changes. With it, end of stdin does **not** stop the coordinator. It stops on `quit` in the shell
  or on the bridge op `shutdown`.
- `Bridge` class (`bridge.hpp` / `bridge.cpp`): one accept thread and one reader thread per connection.
  It splits the byte stream into lines (newline-delimited JSON, max 64 KB per line), parses each line and
  pushes `{conn, json}` into a mutex-protected queue. **The bridge threads never call MPI** (FUNNELED is
  kept). Malformed JSON gets an error reply from the reader thread directly.
- The coordinator's main thread pops requests, runs them and writes the reply with `Bridge::reply(conn, json)`.
  A socket send is not an MPI call, and each connection has its own send mutex. Every reply echoes the
  request `id`, so replies may come back in any order.
- **Two kinds of operations** keep the dashboard live during a long upload:
  - *quick* (snapshot, files, events, crash, restore, cut add/remove, power, precopy, lead) are also served
    **inside `poll_events`**, which `put_file` and `get_file` already call while they wait. A re-entrancy
    flag stops recursion. `faulttest` already crashes nodes in the middle of an upload, so this is safe.
  - *heavy* (put, get, delete) run only from the main loop, one at a time, in arrival order.
- Binds to `127.0.0.1` only, with no authentication (a local demo tool). Port in use leads to a clear error and exit code 2.

### 2. Bridge operations (JSON, documented in `protocol.md` §2)
| op | arguments | reply (besides `id`, `ok`) |
|---|---|---|
| `snapshot` | | time, precopy, lead, nodes[] (rank, zone, state, heartbeat_age, chunks, mb, crashed, power_off), zones[] (powered, current/next cut), cuts[] (id, zone, start, duration, status, starts_in, ends_in), health (histogram, repairs, below_target, protection, precopied, trimmed, chunk_seconds, last_recovery), counts, last_event_id |
| `files` | | files[] (name, size, chunks, version) |
| `events` | `since` | events[] (id, time, event, node, detail) from an in-memory ring of the last 500 (`log_event` also fills it) |
| `put` | `path`, `name` | size, chunks, seconds, mb_per_s |
| `get` | `name`, `out` | seconds, bad_replicas, timeouts, degraded |
| `delete` | `name` | chunks_freed |
| `crash` / `restore` | `rank` | |
| `cut_add` | `zone`, `in_s` or `at` ("HH:MM"), `duration_s` | cut id, `warning` if no zone stays powered |
| `cut_remove` | `id` | |
| `power` | `zone`, `on` | |
| `precopy` | `on` | |
| `lead` | `seconds` | |
| `shutdown` | | (used by scripts for a clean stop) |
Errors: `{"id": n, "ok": false, "error": "..."}`. `put_file` and `get_file` keep their printouts and also set
a `last_error_` string where they print errors today, so the bridge can return the reason.

**Files move by local path, not through the socket.** FastAPI saves an upload to a temp file and sends its
path. For a download, the coordinator writes to a temp path chosen by FastAPI. Both run on the same
machine, and this avoids sending 256 MB as base64 over JSON. The limit is documented: the API and the
coordinator must share a disk.

### 3. Refactor in the coordinator (no behaviour change)
- Add `nodes_json()`, `health_json()`, `cuts_json()`, `files_json()` next to the existing `print_*` functions.
  They reuse the same helpers (`state_name`, `live_count`, `count_unprotected`, `unrepaired_chunks`,
  `schedule_.list()`, the metric counters). The shell output stays exactly as it is.
- `execute()` stays the shell entry point. A new `handle_request(json)` maps bridge ops onto the same internal
  functions (`crash_node`, `add_cut`, `schedule_.stop`, `put_file`, ...). Validation is shared: rank
  1..6, zone A/B/C, durations > 0.

### 4. File delete (new, also the shell command `rm <name>`)
`delete_file(name)`:
1. Remove the file from `files_`.
2. For each of its chunks that **no other file references**: send `DELETE` (tag 5, Phase 3) to every holder
   that is up, erase the chunk from `chunks_`, update `node_chunks_`, and drop its repair attempts and
   in-flight repairs.
3. Save the metadata and log `file_deleted` (`chunks_freed=`).

The metadata is changed first, as in trimming (D-023). A node that is down keeps a harmless stray file.
A late `REPLICA_ACK` for a deleted chunk is ignored: `handle_replica_ack` gets a guard so it does not
re-create the entry. Delete is refused while a put or get is running, because it is heavy and runs in the queue.

### 5. FastAPI (`dashboard/backend/app/`)
- `bridge.py`: `BridgeClient` (asyncio). It keeps one persistent connection, uses request ids, and runs a
  reader task that resolves futures by id (out-of-order replies are fine). It reconnects automatically.
  Timeouts are 5 s for quick ops and 600 s for put/get. "Not connected" maps to HTTP **503**.
- `config.py`: `SHARDVAULT_BRIDGE` (default `127.0.0.1:7070`), and the temp folder for transfers.
- `models.py`: Pydantic request bodies. Bad input (zone, rank, duration) is rejected with 422 before it reaches the coordinator.
- Endpoints (the `protocol.md` §3 table, completed):
  `GET /health` (plus coordinator connected/down) · `GET /snapshot` · `GET /nodes` · `GET /metrics` ·
  `GET /files` · `POST /files` (multipart, streamed to disk in 1 MB pieces) · `GET /files/{name}`
  (`FileResponse`, the temp file is removed afterwards) · `DELETE /files/{name}` ·
  `POST /nodes/{rank}/crash|restore` · `GET|POST /power-cuts` · `DELETE /power-cuts/{id}` ·
  `POST /zones/{zone}/power` · `PUT /settings` (precopy, lead_s) · `GET /events?since=`.
- Coordinator error mapping: unknown file or cut leads to 404, other refusals to 400.

### 6. React dashboard (`dashboard/frontend/src/`, plain CSS + SVG)
- `api.ts` (typed fetch client), `types.ts` (mirrors the snapshot), `useSnapshot.ts` (polls `/snapshot`
  every 1 s, keeps the last 120 samples for the chart, fetches `/events?since=` in the same tick).
- Components: `ConnectionBanner`, `PolicyBar` (pre-copy switch, lead time), `ZoneGrid` / `ZoneColumn` /
  `NodeCard`, `SchedulePanel`, `FilesPanel` (XHR upload for the progress bar), `HealthPanel`,
  `CopiesChart` (stacked SVG area), `EventFeed`.
- Vite dev proxy `/api` → `http://127.0.0.1:8000`, so the browser has no CORS issue. The existing CORS
  setting stays for direct use.
- Every button shows the error text from the API in a toast. It never fails silently.

### 7. Scripts
- `scripts/start_dashboard.ps1 [-DataDir data] [-Port 7070]`: builds if needed, then opens 3 windows (cluster with
  `--bridge` and its `sv>` shell, uvicorn, Vite) and the browser.
- `scripts/bridgetest.ps1`: an end-to-end test with real MPI. It starts the cluster with `--bridge 7071` on a temp data dir,
  then runs `dashboard/backend/tests/e2e/test_e2e.py` (pytest, marked `e2e`, skipped by default) through FastAPI's
  TestClient against that bridge, then sends `shutdown`.
- `scripts/test.ps1`: adds the frontend `npm run build` + `npm run lint`, the new unit test, and `bridgetest`
  (skipped with `-Quick`).

## Files
| File | Change |
|---|---|
| `core/include/shardvault/bridge.hpp`, `core/src/bridge.cpp` (new) | Winsock server, line framing, request queue, `reply()` |
| `core/include/shardvault/coordinator.hpp`, `core/src/coordinator.cpp` | `--bridge` mode, `handle_request`, quick/heavy dispatch, `*_json()`, event ring, `delete_file` + `rm`, `last_error_`, ack guard |
| `core/src/main.cpp` | `--bridge [port]` option |
| `core/CMakeLists.txt` | add `bridge.cpp`; `test_bridge` (links `ws2_32`) |
| `core/tests/test_bridge.cpp` (new) | loopback socket tests, no MPI |
| `dashboard/backend/app/{main,bridge,config,models}.py` | API |
| `dashboard/backend/tests/{fake_coordinator.py,test_api.py,test_bridge_client.py}`, `tests/e2e/test_e2e.py` | tests |
| `dashboard/frontend/src/**`, `vite.config.ts` | dashboard |
| `scripts/start_dashboard.ps1`, `scripts/bridgetest.ps1` (new), `scripts/test.ps1` | run and test |
| `docs/` | protocol §1b/§2/§3, architecture (bridge + sequence diagram), decisions D-027+, setup (npm install), demo §7, testing, progress log, team table, README, `plans/phase-4.md` |

## Tests
**C++ unit (`test_bridge`, no MPI):** 2 lines in one packet and 1 line split across 2 packets arrive in order;
a reply reaches the right connection with its id; malformed JSON gets an error reply; a line that is too long is
refused; a client disconnect is cleaned up; `stop()` joins every thread. Existing 5 unit tests unchanged.

**MPI scenarios:** `selftest`, `faulttest`, `cuttest` on/off and the comparison must pass **unchanged**.
`selftest` gains delete checks: `rm` removes the file; chunk files only it used disappear from disk; a chunk
shared with another file survives and that file still downloads byte-identical.

**Backend (pytest, fake coordinator = asyncio TCP server with canned state):** every endpoint; 422 on bad
input; 503 when the coordinator is down and recovery after it comes back; 404 and 400 mapping; upload and
download round trip; replies out of order (a slow `put` while `snapshot` is answered).

**End-to-end (`bridgetest.ps1`, real 7-rank cluster):**
1. The snapshot shows 6 ALIVE nodes.
2. Upload 8 MB, it is listed, and the download is byte-identical.
3. Crash node 3: DEAD within 5 s, then restore to ALIVE.
4. With lead 4, cut B in 8 s for 6 s: LEAVING, then OFF, then ALIVE, with a `protected` event.
5. **During a 64 MB upload the snapshot keeps answering in under 1 s.**
6. Delete the file: the list is empty and the chunk files are gone.
7. Shutdown exits with code 0.

**Frontend:** `npm run build` (TypeScript) and `npm run lint` pass. A manual browser walk-through follows `demo.md` §7.

## Order of work (checkpoints)
1. `Bridge` class + `test_bridge`. **Checkpoint: ctest green (6 tests).**
2. Coordinator: `--bridge`, `*_json()`, event ring, `handle_request`, quick/heavy dispatch, `shutdown`.
   **Checkpoint: talk to it by hand with a small Python socket client; selftest, faulttest and cuttest still pass.**
3. `delete_file` + `rm` + selftest checks. **Checkpoint: selftest green.**
4. FastAPI client, endpoints, fake coordinator, tests. **Checkpoint: pytest green.**
5. `bridgetest.ps1` + e2e test. **Checkpoint: end-to-end green against the real cluster.**
6. React dashboard, `start_dashboard.ps1`. **Checkpoint: build + lint, then a manual run of the Phase 3 blackout from the browser.**
7. `test.ps1`, docs, progress log, then the review and git steps (branch, files, commit message and commands
   handed to you; you run git).

## Risks
| Risk | How it is handled |
|---|---|
| A bridge thread accidentally calls MPI | the bridge has no MPI include; only `handle_request` on the main thread touches the coordinator |
| Serving quick ops inside `poll_events` while a put is running | re-entrancy flag; the quick set is limited to ops that are already safe mid-upload (faulttest crashes nodes mid-put) |
| Dashboard freezes during a 256 MB upload | quick ops are served during heavy ops; the e2e test checks snapshot latency during an upload |
| 256 MB through FastAPI uses too much memory | stream to disk in 1 MB pieces; pass by path |
| Coordinator not running or restarted | 503 + banner in the UI; the client reconnects by itself |
| Winsock under MSYS2 g++ | `ws2_32` is already linked (Phase 0); `winsock2.h` before `windows.h`; `WSAStartup` / `WSACleanup` in `Bridge` |
| Port 7070 in use | clear error and exit code 2; `-Port` in the scripts |
| Phase 1 to 3 behaviour breaks | no change without `--bridge`; selftest, faulttest and cuttest re-run at checkpoints 2, 3 and 7 |

## Decisions I will record (tell me if you disagree with any)
- D-027: bridge threads only do sockets and a queue; the main thread runs requests and sends replies; quick ops are
  also served inside `poll_events`, heavy ops one at a time from the main loop.
- D-028: files move by local path, not through the socket (same machine; documented limit).
- D-029: the bridge binds 127.0.0.1, no authentication.
- D-030: delete uses reference counting across files: metadata first, then `DELETE` to holders that are up;
  holders that are down keep a harmless stray file.
- D-031: the dashboard polls `/snapshot` every 1 s; chart history is kept in the browser.
- D-032: with `--bridge`, the end of stdin does not stop the coordinator; `quit` or `shutdown` does.

## Out of scope for this phase
Running the API and the coordinator on different machines, authentication, WebSocket push, garbage collection of
stray chunk files left by nodes that were down during a delete, downloading the schedule from IESCO/LESCO,
the Phase 5 experiments (CSV + plots), and electing a new coordinator.
