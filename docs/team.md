# Team & Workflow

## Members and ownership

| Member | GitHub | Owns |
|---|---|---|
| Member 1 | `@...` | MPI core: coordinator, storage nodes, protocol, heartbeat, repair |
| Member 2 | `@...` | OpenMP hashing, pre-emptive replication scheduler, benchmarks & experiments |
| Member 3 | `@...` | FastAPI bridge client, React dashboard, demo script |
| Everyone | | docs, testing, final report & slides |

Team: Bisma Maheen, Jawad Mansoor, Tania Khawar. *(Still to fill in: GitHub usernames and which member owns which area; the report's Appendix B has the same placeholders.)*

## Git workflow

1. Pull the latest: `git checkout main && git pull`
2. Branch: `git checkout -b feat/core-heartbeat` (areas: `core`, `omp`, `api`, `ui`, `docs`, `exp`)
3. Commit often using [Conventional Commits](https://www.conventionalcommits.org/):
   `feat(core): add heartbeat sender`, `fix(api): handle bridge timeout`, `docs: update protocol`
4. Push and open a PR: `git push -u origin HEAD` then `gh pr create`
5. One teammate reviews, then **squash merge** into `main`.

Rules:
- Do not push directly to `main`.
- A change in behaviour also updates the matching doc (`protocol.md`, `architecture.md`, `decisions.md`).
- Every working session ends with an entry in `progress-log.md`.

## Phases

| Phase | Content | Status |
|---|---|---|
| 0 | Setup, skeleton, docs, repo, MPI+OpenMP hello-world | ✅ done |
| 1 | Chunking, SHA-256 (OpenMP), PUT/GET, 3 replicas, W=2/R=2 | ✅ done (pending merge) |
| 2 | Heartbeats, failure detection, automatic repair | ✅ done (pending merge) |
| 3 | Power zones, schedule, pre-emptive replication, trimming | ✅ done (pending merge) |
| 4 | TCP bridge, FastAPI API, React dashboard, file delete | ✅ done (pending merge) |
| 5 | Experiments E1–E5 | ✅ done (final run 2026-12-21; pending merge) |
| 6 | Report, slides, demo | 🟡 drafts done (`report/`, `docs/demo-script.md`); review, placeholders and browser rehearsal pending |
