# Review and demo guide

How to build, test, and see ShardVault yourself. All commands are for **PowerShell**, run from the
project folder (`d:\sem-7\pdc-lab\pdc-project`). Open a **new** terminal first if you installed tools
recently, so PATH is up to date.

## 1. Check that the tools are found
```powershell
g++ --version ; cmake --version ; mpiexec -help | Select-Object -First 1
```

## 2. Build and run every automated check (about 20 seconds)
```powershell
.\scripts\test.ps1
```
Expected end: `100% tests passed out of 2`, `SELFTEST PASSED`, `1 passed`, then `ALL CHECKS PASSED`.

## 3. See the distributed storage working
Make a test file, store it, list it, see which node holds what, and get it back:
```powershell
$f = "$env:TEMP\demo.bin"
$b = New-Object byte[] 5000000; (New-Object Random 7).NextBytes($b); [IO.File]::WriteAllBytes($f, $b)

.\scripts\run_cluster.ps1 put $f report.bin       # 5 chunks x 3 copies
.\scripts\run_cluster.ps1 ls
.\scripts\run_cluster.ps1 status                  # chunks per node, grouped by zone A/B/C
.\scripts\run_cluster.ps1 get report.bin "$env:TEMP\copy.bin"
(Get-FileHash $f).Hash -eq (Get-FileHash "$env:TEMP\copy.bin").Hash     # True
```
Each command starts a fresh set of 7 MPI processes. The data survives between commands.

Or use the interactive shell (type commands at the `sv>` prompt, `quit` to leave):
```powershell
.\scripts\run_cluster.ps1
```
If typing in the shell does nothing for you, tell me; the one-command form above always works.

## 4. Look at what is stored on disk
```powershell
Get-ChildItem data -Directory | ForEach-Object { "{0}: {1} chunks" -f $_.Name, (Get-ChildItem $_.FullName -Filter *.chunk).Count }
Get-Content data\metadata.json | Select-Object -First 25     # file -> chunks -> which nodes hold them
Get-ChildItem data\node_1 | Select-Object -First 3           # chunk files are named by their SHA-256
```
Nodes 1-2 are zone A, 3-4 zone B, 5-6 zone C. Every chunk should appear on one node of each zone.
Delete the `data` folder at any time to start from scratch: `Remove-Item -Recurse -Force data`
(it is git-ignored).

## 5. Break something and watch it survive
```powershell
.\scripts\run_cluster.ps1 selftest 64          # also damages one stored copy and still returns correct data
.\scripts\run_cluster.ps1 -Processes 4 selftest 8     # only 3 storage nodes: fewer copies, still works
```
To damage a stored copy yourself (after the `put` in section 3), flip one byte of the first copy of
chunk 0, then download again:
```powershell
$m = Get-Content data\metadata.json -Raw | ConvertFrom-Json
$c = $m.files.'report.bin'.chunks[0]
$victim = "data\node_$($c.replicas[0])\$($c.hash).chunk"
$bytes = [IO.File]::ReadAllBytes($victim); $bytes[0] = $bytes[0] -bxor 0xFF; [IO.File]::WriteAllBytes($victim, $bytes)

.\scripts\run_cluster.ps1 get report.bin "$env:TEMP\copy.bin"      # says: 1 damaged replica(s) skipped
(Get-FileHash $f).Hash -eq (Get-FileHash "$env:TEMP\copy.bin").Hash # still True
```

## 5b. Watch a node fail and the system repair itself (Phase 2)
```powershell
.\scripts\demo_failure.ps1
```
About 15 seconds. It stores a 10 MB file, crashes node 3, and prints what happens:
- about 3 s after the crash: `node 3 (zone B) is DEAD`
- a moment later: `recovered: every chunk is back to 3 live copies`
- the download still works and the copy is identical (`True` at the end)
- `restore 3`: `node 3 is ALIVE again`
- the event log (`events.csv`) with a timestamp for every step

Try it by hand with the interactive shell (a crash only lasts while the program runs, so do it in one session):
```powershell
.\scripts\run_cluster.ps1
sv> put C:\path\to\some\big\file.bin big.bin
sv> crash 3
sv> nodes          # node 3 turns DEAD after about 3 s
sv> health         # live-copy counts, repairs, chunk-seconds below target
sv> get big.bin C:\path\to\copy.bin
sv> restore 3
sv> quit
```
Or run the full automated scenario (4 crash scenarios, 21 checks, about 20 s):
```powershell
.\scripts\run_cluster.ps1 faulttest
```

## 5c. A load-shedding blackout, with and without the new feature (Phase 3)
```powershell
.\scripts\demo_blackout.ps1            # both runs, about 45 s each (-Mode on or -Mode off for one)
.\scripts\cuttest.ps1                  # the automated comparison with a table (about 90 s)
```
With the feature **on**: 6 s before the cut `nodes` 3 to 6 turn `LEAVING` and chunks are copied into zone A
(`protected`), at the cut they turn `OFF` (no `node_dead`), reads keep working, when the power returns they are
`ALIVE` and the extra copies are trimmed after 10 s. With the feature **off**: the nodes go silent, are declared
`DEAD` 2 to 3 s later and repair only starts then.

By hand:
```powershell
.\scripts\run_cluster.ps1
sv> put C:\path\to\big.bin big.bin
sv> lead 10                 # start copying 10 s before a cut (default 30)
sv> cut B in 15 for 20      # zone B loses power in 15 s, for 20 s
sv> cut C in 15 for 20
sv> cuts                    # the schedule, with countdowns
sv> nodes                   # B and C: LEAVING, then OFF, then ALIVE again
sv> health                  # copies that stay on, bytes pre-copied, protection status
sv> precopy off             # run the same blackout again, but the coordinator ignores the schedule
sv> power B off             # or: an immediate cut, and 'power B on' to end it
```
`cut B at 18:30 for 3600` uses a wall-clock time. The schedule is saved in `data\schedule.json`.

## 6. The OpenMP speedup
```powershell
foreach ($t in 1,2,4,8) { .\scripts\run_cluster.ps1 --threads $t selftest 128 | Select-String "stored" }
```
Compare the `hashing ... s on N OpenMP threads` figures.

## 7. The dashboard (Phase 4)
```powershell
.\scripts\start_dashboard.ps1          # cluster + API + UI in three windows, then the browser opens
```
Open http://localhost:5173. A guided run of the Phase 3 blackout from the browser:
1. **Files**: upload a big file (50 MB or more); it appears in the list. The zones show 2 nodes each, all ALIVE, and **Health** shows every chunk with 3+ copies.
2. Set **Lead time** to 10 and leave **Pre-emptive replication ON**. In **Load-shedding schedule** add zone B, in 15 s, duration 20, and the same for zone C.
3. After 5 s the nodes of B and C turn **LEAVING** (amber), **Health** says *copying*, then *PROTECTED*. At the cut they turn **OFF** and the zone headers say *NO POWER, back in ...*. No `node_dead` in **Events**; the **Copies over time** chart stays at 2+ copies.
4. Download the file during the cut: it works. When the power returns the nodes turn ALIVE, and 10 s later *trimmed afterwards* grows as the extra copies are removed.
5. Switch pre-copy **OFF**, add the same cuts again: now the nodes go silent, turn **DEAD** 2 to 3 s after the cut, the chart drops to 2 copies and *at-risk chunk-seconds* grows.
6. Per node you can also **Crash** / **Restore**, per zone **Cut power** / **Restore power**, and **Delete** a file.

Stop it by closing the three windows, or `quit` in the cluster window. The API alone (no cluster): `cd dashboard\backend ; .\.venv\Scripts\python -m uvicorn app.main:app --port 8000`, then http://localhost:8000/health shows `"coordinator": false`
and http://localhost:8000/docs lists the endpoints. The end-to-end check without a browser is `.\scripts\bridgetest.ps1`.

## 8. Reviewing the code (suggested reading order)
1. `core/include/shardvault/config.hpp` and `protocol.hpp` (constants and message layout)
2. `core/include/shardvault/health_tracker.hpp` and `repair_planner.hpp` (short, pure logic)
3. `core/src/storage_node.cpp` (what a node does: store, serve, heartbeat, copy)
4. `core/src/coordinator.cpp`: `poll_events`, `repair_tick`, `put_file`, `get_file`, `faulttest`
5. `core/tests/` (what is checked), then `docs/decisions.md` (why it is built this way)

In VS Code: `git diff` / the Source Control panel shows every changed file before you commit.
`git status` should list only source, docs and scripts. `build/`, `data/`, `.venv/` and
`node_modules/` are ignored.
