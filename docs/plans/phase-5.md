# Phase 5 Plan: experiments E1 to E5 (CSV, plots, results)

(When approved, this file is copied to `docs/plans/phase-5.md`, like the earlier phases.)

## Context
Phases 1 to 4 are built, tested and pushed. Phase 5 produces the **measured evidence** for the report.
`docs/testing.md` defines five experiments. Today only smoke numbers exist (Phase 1 hashing table, Phase 3
cuttest at 48 MB / 10 s cut / 6 s lead). Each experiment now gets:
- a repeatable runner,
- raw CSV in `experiments/<exp>/`,
- PNG plots,
- a summary table filled into `testing.md`.

Earlier phases left these open (progress log): the final E1 at **256 MB, 60 s cut, 30 s lead**, repeated,
and the copy rate for about 256 chunks.

Your choices: **matplotlib** for the plots (own venv in `experiments/`), **5 runs** per configuration
(full suite about 40 min), **E3 on one machine** with the CPU and disk limit explained in the report.

Branch: `feat/exp-phase5-experiments` from `main`.

## What you will be able to do afterwards
```powershell
.\scripts\experiments.ps1                 # all of E1-E5, 5 runs each, about 40 min, then the plots
.\scripts\experiments.ps1 -Only E2,E5     # a subset
.\scripts\experiments.ps1 -Quick          # small sizes, 1 run, short cut: smoke check in about 4 min
```
The output goes to `experiments/`:
- `e1/` to `e5/`: `results.csv` and `*.png`
- `env.txt`: CPU, cores, RAM, OS, MS-MPI and g++ versions, git commit and date
- `summary.md`: the mean and min to max of each metric, ready to paste into the report

## Design

### 1. Core changes (C++). Without the new options, behaviour is unchanged.
**a. Parameterised `cuttest` (E1):** `cuttest <on|off> [MB] [cut_s] [lead_s]`.
- The defaults stay at 48 / 10 / 6, so `test.ps1` and `cuttest.ps1` are unchanged.
- The cut starts `lead_s + 10` s after scheduling (today it starts a fixed 10 s later).
- New: one `SAMPLE t=<s from cut start> c0= c1= c2= c3=` line per second. This is the histogram of
  **powered** copies, the same physical-truth count the chunk-seconds accumulator uses
  (`coordinator.cpp`, around the `cnt_under_full_` update). It gives the E1 timeline plot.

**b. Runtime replication factor (E4, E3):** `--replicas <1..3>` (default `kReplicationFactor` = 3).
- A new member `replicas_` replaces `kReplicationFactor` inside the coordinator:
  - `place_chunk`: keep the one-per-zone choice, then keep the N least-loaded of those.
  - every `desired_copies(..., kReplicationFactor)` call: repair, trim, health, the JSON builders.
- Write and read quorum become `min(2, N)`.
- Meant for experiments on a fresh data folder. This is documented, and a warning is printed when the
  metadata already holds chunks.

**c. `bench <MB> [runs]` command (E3, E4):**
- Each run: upload a random file, download it and compare, measure bytes on disk, then `rm` it.
  Delete already exists from Phase 4.
- Prints one `RESULT run= nodes= replicas= threads= put_s= put_mbps= hash_s= get_s= get_mbps= disk_mb=`
  line per run.
- `put_file` gets an optional `PutStats*` out-parameter (seconds, hash seconds, timeouts), filled where it
  already computes them (`coordinator.cpp`, the end of `put_file`). The printout is unchanged.

**d. `recoverytest <MB> [rank]` command (E5):**
- Upload MB and wait for 3 copies. Crash a node (default 3). Measure:
  - **detect_s**: crash to dead
  - **repair_s**: dead to `fully_repaired()`
  - chunks lost from the node, copies made, MB copied
- Then restore and wait until the trim is done, so the runs are independent.
- Prints `RESULT`. Reuses the helpers `faulttest` already uses (`crash_node`, `wait_until`,
  `fully_repaired`, `write_random_file`).

**e. `sv_bench` executable (E2, no MPI):** `sv_bench hash <MB> <threads> [reps]`.
- Builds MB of 1 MB pseudo-random chunks in memory and hashes them with the **same**
  `#pragma omp parallel for schedule(dynamic)` loop over `sha256_hex` as `put_file`.
- Prints the minimum and mean time over the repetitions.
- Checks that the parallel digests equal a sequential pass, so a wrong result fails.
- It is separate from MPI, so the measurement is hashing only, with no messaging or disk.
- `CMakeLists.txt`: a new target linked to OpenMP only.

### 2. Experiments (5 runs each, every run on a fresh temp data folder)
| Exp | What runs | Varies | Measured / plotted |
|---|---|---|---|
| **E1** blackout | `cuttest off|on 256 60 30` | pre-copy off/on | at-risk and unavailable chunk-seconds, probe ok/timeouts/degraded/failed, max/avg read latency, MB pre-copied, trimmed, time to protect. **Plots:** bar chart off vs on (mean, min–max bars); timeline of chunks with fewer than 2 powered copies, with the lead and cut windows shaded |
| **E2** OpenMP hashing | `sv_bench hash 256 p 5` | p = 1, 2, 4, 8 | time, speedup T1/Tp, efficiency. **Plot:** speedup vs threads with the ideal line. The report notes that 4 cores / 8 threads means p = 8 uses hyper-threading |
| **E3** node scaling | `mpiexec -n k bench 256 5` | k = 2..7 (1–6 nodes); two series: `--replicas 1` (pure spreading) and default (copies = min(3, nodes)) | put and get MB/s. **Plot:** throughput vs nodes |
| **E4** replication cost | `mpiexec -n 7 --replicas N bench 256 5` | N = 1, 2, 3 | put/get MB/s, disk MB (expected about N × 256). **Plot:** throughput and disk vs N |
| **E5** crash recovery | `recoverytest MB` | MB = 64, 128, 256 | detect_s, repair_s, MB re-copied. **Plot:** stacked bar detect + repair vs MB |

The runners check sanity like `cuttest.ps1` does and say clearly when a run is wrong:
- E1 ON: at-risk below 1 per run; E1 OFF: at-risk above ON.
- E2: digests match.
- E4: disk_mb within 5 % of N × 256.
- E5: detect_s between 2 and 4.5.

### 3. Harness
- `scripts/experiments.ps1 [-Only E1,..] [-Runs 5] [-Quick] [-Out experiments]`:
  - builds if needed and writes `env.txt`;
  - runs each experiment and parses its `RESULT` / `SAMPLE` lines into CSV (the same parsing as
    `cuttest.ps1`, moved into a shared function);
  - then calls the plot script.
  - `-Quick` uses 16 MB, a 6 s cut, a 4 s lead and 1 run.
- `experiments/plot.py` (matplotlib, `Agg` backend): reads the CSVs, writes the PNGs and `summary.md`.
  The `dataviz` skill is followed for chart style: readable axes, units, error bars as min–max,
  colourblind-safe colours.
- `experiments/requirements.txt` (`matplotlib`), with the venv at `experiments/.venv` (git-ignored).
  `docs/setup.md` gets the one-time install.
- Committed: the CSVs, PNGs, `summary.md` and `env.txt` from the final full run. They are small, and the
  report needs them in the repo.

## Files
| File | Change |
|---|---|
| `core/src/coordinator.cpp`, `core/include/shardvault/coordinator.hpp` | `replicas_`, `cuttest` arguments and `SAMPLE`, `PutStats`, `bench`, `recoverytest`, help text |
| `core/src/main.cpp` | `--replicas` option |
| `core/tools/sv_bench.cpp` (new), `core/CMakeLists.txt` | E2 benchmark executable |
| `scripts/experiments.ps1` (new), `scripts/test.ps1` | runner; test.ps1 adds `sv_bench hash 16 2 1` (digest check) and one `bench 8 1` smoke run |
| `experiments/plot.py`, `experiments/requirements.txt` (new), `.gitignore` | plots; ignore `experiments/.venv` and `experiments/**/tmp` |
| `experiments/e1..e5/*`, `env.txt`, `summary.md` | results of the final run |
| `docs/` | `testing.md` (method + Results table + plots), `decisions.md` D-033+, `protocol.md` §1b (new commands), `setup.md`, `progress-log.md`, `team.md`, `README.md`, `plans/phase-5.md` |

## Verification
1. Build plus ctest 6/6. **The full `test.ps1` passes unchanged**, which shows the defaults kept the
   Phase 1–4 behaviour. Also `selftest` with `--replicas 2` (copies = 2) and `--replicas 1`.
2. Each new command by hand on 7 ranks: `bench 16 2`, `recoverytest 32`, `cuttest on 16 6 4` (SAMPLE lines present), `sv_bench hash 64 4 3`.
3. `experiments.ps1 -Quick`: every CSV and PNG is produced and every sanity check is green.
4. The full `experiments.ps1` (about 40 min). I look at every plot. Then I fill in the `testing.md` Results
   table with the actual numbers, including the surprising ones (for example, E3 throughput may fall with
   more nodes on one laptop, and the report explains why).
5. Then the git steps are handed to you: branch, files, commit message and commands. You run git.

## Order of work (checkpoints)
1. `sv_bench` + E2 runner + plot. **Checkpoint: E2 CSV and speedup plot.**
2. `PutStats`, `--replicas`, `bench`. **Checkpoint: test.ps1 green; E3/E4 quick run.**
3. `recoverytest`. **Checkpoint: E5 quick run.**
4. `cuttest` arguments + `SAMPLE`. **Checkpoint: test.ps1 green (cuttest defaults unchanged); E1 quick run.**
5. `experiments.ps1 -Quick` end to end, then the full run, the results in the docs, and the git steps.

## Risks
| Risk | How it is handled |
|---|---|
| `--replicas` breaks the normal path | the default 3 is identical; the full test.ps1 and selftest at N = 1/2 |
| Noise on a laptop (background apps, turbo, disk cache) | 5 runs, min–max shown, environment recorded, the same file seed; the report says it is one machine |
| A 60 s E1 run fails in the middle and wastes 25 min | `-Quick` first; each run is independent and appended to the CSV at once; `-Only E1 -Runs n` to redo |
| Pre-copy of 256 chunks does not finish within the 30 s lead | that is a result: time-to-protect and `unprotected_at_cut` are recorded (Phase 3 measured 0.5 s for 54 chunks) |
| Temp data fills the disk (E4 is about 768 MB per run) | a fresh temp folder per run, deleted afterwards |

## Decisions I will record
- D-033: the replication factor can be set at run time (`--replicas`, default 3) for experiments only, on a fresh data folder.
- D-034: E2 uses a separate `sv_bench` without MPI, so hashing is measured alone.
- D-035: the harness is PowerShell runners that write CSV, and Python/matplotlib that makes the PNGs. The environment is recorded, and the results are from one machine.
- D-036: the E1 final parameters are 256 MB, a 60 s cut of B and C, a 30 s lead, and the cut starting 40 s after it is scheduled. E3 has two series (N = 1 and N = min(3, nodes)).

## Out of scope
Multi-machine MPI runs, showing the results in the dashboard, writing the report and slides (Phase 6), and
any change to the replication or repair algorithms themselves.
