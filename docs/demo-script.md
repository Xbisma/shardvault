# Demo script (6 minutes)

Presenter's script for the live demo (slide 9 of `report/ShardVault_Slides.pptx`). The dashboard steps are taken from `demo.md` section 7.
**Status:** the whole flow was run once on 2026-12-21 against the real cluster and FastAPI (the calls the dashboard makes), with a 200 MB file; the text-mode fallback was run too. On 2026-12-24 the dashboard was redesigned (D-042); the steps below use its new names, and every button, and a 200 MB upload with a crash, was tried in a browser on a stand-in for MPI. Rehearse the whole script once on the demo laptop.

Measured in that run (cut zones B and C in 15 s for 20 s, lead time 10 s):

| Step | Result |
|---|---|
| Upload 200 MB | 11.2 s; the snapshot stayed live (slowest answer 222 ms), 200 chunks with 3+ copies |
| Crash node 3 | DEAD after 3.0 s, every chunk back to 3 copies after 6.5 s |
| Cut, pre-copy OFF | nodes DEAD 2.7 s after the cut; all 200 chunks down to one powered copy; 1075 at-risk chunk-seconds; trim after the power returned |
| Cut, pre-copy ON | LEAVING at 5 s, *copying*, **protected at 9.8 s**, OFF at 15 s, **no `node_dead`**, 0 at-risk chunk-seconds, 201 MB pre-copied, surplus trimmed 10 s after the power returned |
| Download during the cut (ON) | worked, 200 MB in 7.0 s (say so, or use a small file) |
| Delete | file list empty, 0 MB on every node |

## Before you go on stage (pre-flight, 5 minutes)

- [ ] **Laptop on AC power**, sleep and screen-off disabled, other heavy programs closed (Windows can pause processes on a loaded or battery-throttled machine; this is exactly what disturbed the experiments).
- [ ] Ports **7070, 8000, 5173** free (no cluster from an earlier run: `Get-Process shardvault -ErrorAction SilentlyContinue` shows nothing).
- [ ] Built: `.\scripts\build.ps1` finished; `dashboard\backend\.venv` and `dashboard\frontend\node_modules` exist (`docs\setup.md`).
- [ ] A **200 MB test file** ready (a 50 MB file also works, but the cut then protects faster):
  `$b = New-Object byte[] 200MB; (New-Object Random 5).NextBytes($b); [IO.File]::WriteAllBytes("$env:USERPROFILE\Desktop\demo200.bin", $b)`
- [ ] Start with an empty store: `Remove-Item -Recurse -Force data` (it is git-ignored), then `.\scripts\start_dashboard.ps1`.
- [ ] Browser at http://localhost:5173, full screen, zoomed out until the city and the street are visible together. The headline says "All three zones have power." **Internet on** (for the font; without it the page still works).
- [ ] Settings in the dashboard: drag the yellow handle left of the sky to **10 s**, switch **Copy ahead of cuts OFF** (we start with the blind coordinator).
- [ ] **Record a backup video** of one complete run (step for you; Windows: Win+G or any screen recorder) and keep it open in a player.

## Timeline

| Time | Step | Do | Say |
|---|---|---|---|
| 0:00 | Intro | Dashboard on screen: 3 zones, 2 houses each, all *Running*. Every lit window is one stored chunk. | "Seven MPI processes: one coordinator and six storage nodes in three power zones. Every chunk has one copy per zone." |
| 0:30 | 1. Upload | **Files**: drop `demo200.bin` on *Upload a file*. Watch the progress, then the windows light up. | "The file is cut into 1 MB chunks, hashed in parallel with OpenMP and written to three nodes; two acknowledgements commit a chunk." Point at **Copies that will stay on**: every chunk has 3+ copies. |
| 1:10 | 2. Crash a node | **Crash** under node 3. Its house goes dark; after about 3 s the parcels fly. | "No heartbeat for three seconds, so the node is declared dead and the coordinator copies its chunks node to node. The chunk table is back to three copies." Then **Restart** node 3. |
| 2:00 | 3. Cut, pre-copy OFF | **Planned power cuts**: zone B in 15 s for 20 s, zone C in 15 s for 20 s (or click in the sky above a zone). The headline says "Nothing is being copied ahead of it." Watch **What happened** and **Last two minutes**. | "The coordinator does not use the schedule. The nodes simply go silent. For two to three seconds it does not know, chunks have one powered copy, and reads wait for a timeout." Point at *Time on a single copy* growing and at "silent for 3 s and counts as lost" in the log. |
| 3:15 | (wait) | Cut ends, the houses light up again. Wait about 15 s for the trim. | "While the power comes back, the extra copies are trimmed." Use the wait to show slide 10 (E1). |
| 3:45 | 4. Cut, pre-copy ON | Switch **Copy ahead of cuts ON**. Same plan again (zone B and C, in 15 s, for 20 s). | "Now the coordinator reads the schedule." After 5 s parcels fly to zone A and the headline changes from *Moving its copies to safety now* to *Its files are already safe elsewhere*. At the cut both zones go dark; the log has no "counts as lost" line; the chart stays at 2+ copies. |
| 4:50 | Download | Download the file during the cut (200 MB takes about 7 s). | "The download works during the blackout, because the data is already on zone A." |
| 5:20 | 5. Delete | **Delete** the file, then *Delete for good*. | "Reference-counted delete: the chunks disappear from every node." |
| 5:40 | Wrap up | Back to slide 10 or 14. | "Knowing the schedule turned 912 at-risk chunk-seconds into zero." |

Total: about 6 minutes; the two waits (3:15 and the cut itself) are the places to fill with talking.

## If something breaks

| Problem | What to do |
|---|---|
| Headline says "The storage program is not running." | The cluster window died. Close all three windows, `Remove-Item -Recurse -Force data`, run `.\scripts\start_dashboard.ps1` again (takes about 15 s). |
| Port already in use | An old cluster is still running: close its windows (or `quit` in the cluster window), or start with `-Port 7071`. |
| Upload is slow or the page stalls | The laptop is probably on battery or busy. Use a 50 MB file; say so. |
| No "counts as lost" line appears in the OFF run | Detection takes up to 3 s after the last heartbeat; wait, then continue. |
| Anything else | **Text-mode fallback:** `.\scripts\demo_blackout.ps1` runs the same blackout with pre-copy on and off (about 90 s, prints `health` and the event log; "Downloaded copy identical to original: True" at the end). Or play the **backup video**. |

## Facts to quote (all from the final run, `experiments/summary.md`)

- At-risk chunk-seconds: **912 (pre-copy off) → 0 (on)**; worst probe read **2073 ms → 78 ms**; every chunk protected **2.4 s** after the lead window starts.
- Hashing speedup **3.97x** on 8 threads (4 physical cores). Crash detection **2.4 s**; repair about 100 MB/s.
- Honest limits to mention if asked: one laptop, simulated faults, single coordinator, nothing was lost without the feature (three zones already survive two zone losses; the feature removes exposure and slow reads).
