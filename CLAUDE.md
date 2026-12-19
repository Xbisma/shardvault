# ShardVault: notes for AI-assisted work

## Working rules
- Plan each phase first and get approval before implementing it (see the phase table in `docs/team.md`).
- Document everything: each session adds an entry to `docs/progress-log.md`; design choices go in `docs/decisions.md`; protocol, architecture and setup changes update the matching doc in the same commit.
- Work on `feat/<area>-<topic>` branches. Use Conventional Commits. Never push directly to `main`.

## Build & run (Windows, PowerShell)
- Core: `scripts/build.ps1`, then `scripts/run_cluster.ps1` (needs `C:\msys64\ucrt64\bin` and MS-MPI in PATH; the scripts add both).
- Backend: `dashboard/backend`, then `.venv\Scripts\python -m pytest` / `-m uvicorn app.main:app --reload`.
- Frontend: `dashboard/frontend`, then `npm run dev` / `npm run build`.

## Conventions
- C++17, namespace `shardvault`, headers in `core/include/shardvault/`, constants in `config.hpp`.
- MS-MPI is MPI 2.x: avoid MPI-3-only calls (`MPI_Mprobe`, `MPI_Improbe`, neighbourhood collectives).
- Only the coordinator's main thread calls MPI (`MPI_THREAD_FUNNELED`).
- Third-party C++ code is header-only and goes in `core/third_party/`.
