# ShardVault

**Cloud storage that gets ready _before_ the electricity goes.**

_Design and Implementation of a Fault-Tolerant Distributed Cloud Storage System using MPI and OpenMP_

ShardVault works like a small Google Drive spread over several computers. It cuts each file into
1 MB chunks and keeps three copies of every chunk, one in each of three **power zones**.
It also knows the **load-shedding schedule**: before a zone loses power, it copies that zone's chunks to nodes that will stay on.

|               |                                                                                                      |
| ------------- | ---------------------------------------------------------------------------------------------------- |
| **MPI**       | 7 processes: 1 coordinator + 6 storage nodes. Chunks, acks, heartbeats and repairs are MPI messages. |
| **OpenMP**    | SHA-256 fingerprints of many chunks computed in parallel.                                            |
| **Dashboard** | React + FastAPI: upload/download, see nodes, crash a node, add a power cut.                          |

## Quick start (Windows)

Full instructions: [docs/setup.md](docs/setup.md).

```powershell
.\scripts\build.ps1                        # build the C++ core (CMake + Ninja + g++ + MS-MPI)
.\scripts\run_cluster.ps1                  # interactive shell: put / get / ls / status / selftest
.\scripts\run_cluster.ps1 selftest 64      # 64 MB upload, download, corruption check
.\scripts\test.ps1                         # all automated checks (about 4 min; -Quick skips the long MPI scenarios)
.\scripts\demo_failure.ps1                 # watch a node crash, get detected and repaired
.\scripts\demo_blackout.ps1               # watch a load-shedding blackout, with and without pre-copy
.\scripts\cuttest.ps1                     # the same blackout with the feature off and on, compared

.\scripts\start_dashboard.ps1            # cluster with bridge + FastAPI :8000 + React :5173, opens the browser
.\scripts\bridgetest.ps1                 # end-to-end test of the bridge and API with a real cluster
.\scripts\experiments.ps1               # experiments E1-E5 -> experiments\<exp>\results.csv + plots (about 40 min)
```

## Repository layout

```
core/         C++17 MPI + OpenMP engine (coordinator, storage nodes)
dashboard/    backend/ (FastAPI) and frontend/ (React + Vite)
scripts/      build, run and benchmark scripts
experiments/  benchmark results (CSV) and plots
docs/         setup, architecture, protocol, decisions, testing, team, progress log
```

## Documentation

- [Setup](docs/setup.md): tools and environment
- [Architecture](docs/architecture.md): components, data flows, failure handling
- [Protocol](docs/protocol.md): MPI messages, bridge JSON, REST API
- [Decisions](docs/decisions.md): why things are the way they are
- [Testing](docs/testing.md): experiments E1–E5 and results
- [Team](docs/team.md): ownership and Git workflow
- [Progress log](docs/progress-log.md): what was done, session by session

## Status

Phases 0 (setup), 1 (chunking, 3-zone replication, W=2/R=2 quorum, SHA-256 integrity with OpenMP), 2 (heartbeats, failure detection within 3 s, automatic repair), 3 (power zones, load-shedding schedule, copying chunks before a cut, trimming) and 4 (TCP bridge, FastAPI, React dashboard, file delete) are done. Phase 5 (experiments E1 to E5: runners, CSV, plots) is implemented; the final numbers are in [experiments/summary.md](experiments/summary.md) once the full run is done. Next: Phase 6, report and slides. See [docs/team.md](docs/team.md#phases).

## Limitations (by design)

- The power-cut schedule is typed in by hand (not downloaded from IESCO/LESCO).
- The coordinator is a single point of failure; electing a new coordinator is future work.
- At least one zone must have power.
- No login and no encryption.
- For the demo, all nodes run on one laptop; crashes and power cuts are simulated.
