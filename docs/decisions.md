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
