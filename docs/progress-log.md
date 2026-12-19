# Progress Log

One entry per working session, newest at the bottom. Template:

```
## YYYY-MM-DD: <short title>
**Who:**
**Done:**
**Problems:**
**Next:**
```

---

## 2026-12-20: Phase 0: environment, skeleton, docs, repo
**Who:** project setup (with Claude Code)
**Done:**
- Chose the stack: C++17 + MS-MPI + OpenMP (MSYS2 g++), FastAPI, React + Vite. See `decisions.md` D-001 to D-007.
- Installed Microsoft MPI 10.1, MSYS2 (g++ 16.2, CMake 4.5, Ninja, msmpi, libgomp, gdb) and the GitHub CLI. Added MSYS2 to PATH.
- Created the repo layout (`core/`, `dashboard/`, `docs/`, `scripts/`, `experiments/`), `.vscode` tasks and recommended extensions, and GitHub PR/issue templates.
- Hello-world `core/src/main.cpp`: `mpiexec -n 7` prints the coordinator and 6 nodes with zones A/B/C; OpenMP reports 8 threads.
- Backend: FastAPI `/health` and a pytest test that passes. Frontend: Vite React TS placeholder that calls `/health`.
- Vendored `nlohmann/json` v3.12.0.
- Docs: setup, architecture, protocol (draft), decisions, testing plan, team.

**Problems:**
- CMake could not find OpenMP (`cannot find -lgomp`). In MSYS2 the OpenMP runtime is a separate package, `mingw-w64-ucrt-x86_64-libgomp`. Installing it fixed the error, and it is now in `setup.md`.

**Next:**
- Teammates: follow `docs/setup.md` and accept the GitHub invite.
- Fill in names in `team.md`.
- Plan Phase 1: chunking, SHA-256 with OpenMP, PUT/GET with 3 replicas and quorum.
