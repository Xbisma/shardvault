# Phase 6 plan: report, slides, demo

Status: **approved 2026-12-21; drafts done** (report, slides, demo script), review pending. (The earlier version of this file also held the Phase 5b hardening plan; that work is done and recorded in `progress-log.md`, D-037 to D-040.)

## Starting point
- System feature-complete; automated checks green; final experiments E1 to E5 done on 2026-12-21 (commit 5755b19, AC power, no disturbed runs). Numbers are in `experiments/summary.md`.
- Decided earlier: a **Word report** (about 10 to 15 pages, standard structure, no instructor template) and a **PowerPoint deck**.
- Started **without**: dashboard browser walk-through, team names and GitHub users, course details, dashboard screenshots. They appear as visible placeholders (e.g. `[TEAM MEMBER 1: name]`), never invented, and are listed at the end of each step.

## Principles
- **Numbers are never typed by hand.** `report/make_tables.py` reads `experiments/*/results.csv` (and `summary.md` for the cross-check) and writes the tables the report and slides use.
- Design statements come from the code, `architecture.md`, `protocol.md` and `decisions.md`. Anything I cannot verify is marked `[TO CONFIRM]`.
- Honest findings stay in: E2 speedup is 3.97x on 8 threads (4 physical cores); E3 runs on one laptop, so it does not show network scaling; 3 copies cost about 2.2x the upload time; the unexplained machine stalls found in Phase 5b (D-040) are reported as a limitation.

## Steps and checkpoints
1. **Tables and figures.** `report/make_tables.py`, `report/make_figures.py` (architecture, upload/quorum sequence, blackout timeline with and without pre-copy) and the 6 experiment PNGs copied to `report/figures/`. *Checkpoint: you look at the figures.*
2. **Report draft** `report/ShardVault_Report.docx` (docx skill). Outline:
   1. Title page, abstract (about 150 words)
   2. Introduction: the load-shedding problem, objectives, the new idea (copy chunks before a scheduled outage)
   3. Background: MPI point-to-point and non-blocking sends, OpenMP hashing, quorum W + R > N, heartbeats, content-addressed chunks
   4. System design: architecture, nodes and power zones, data model, placement, quorum read/write, failure detection, repair, power simulator and policy, trimming, bridge and dashboard
   5. Implementation: components, threading rule (FUNNELED), testing (6 unit tests, selftest, faulttest, cuttest, bridge test)
   6. Experiments E1 to E5: setup, method, tables, figures, discussion, threats to validity
   7. Limitations and future work (single coordinator, JSON metadata, no GC of stray chunk files, no bridge authentication, no real schedule download, single machine)
   8. Conclusion, references (Dynamo, Raft/Paxos for contrast, MPI standard, OpenMP spec, MS-MPI), appendix (how to run, commands, team contributions)
   *Checkpoint: draft for your review before polishing.*
3. **Slides** `report/ShardVault_Slides.pptx` (pptx skill), 12 to 14 slides with speaker notes: problem, idea, architecture, PDC concept map, data path, failure handling, power-cut feature, live demo, E1 headline, E2, E3 to E5, limitations, conclusion, Q and A. *Checkpoint: draft review.*
4. **Demo script** `docs/demo-script.md`, 6 minutes with timings, based on `start_dashboard.ps1`: upload, crash a node, 20 s cut of B and C with pre-copy OFF then ON, delete. Includes a pre-flight checklist, what to say, recovery steps, and `demo_blackout.ps1` as the text fallback. I time the non-browser parts; the browser part is yours.
5. **Docs close-out.** `progress-log.md` entry, `team.md` phase row, README link to the report.

## Files
`report/make_tables.py`, `report/make_figures.py`, `report/figures/*`, `report/ShardVault_Report.docx`, `report/ShardVault_Slides.pptx`, `docs/demo-script.md`, plus the doc updates above. No core, backend or frontend code changes.

## Verification
1. Report and slides converted to PDF and every page looked at (no overflowing tables, sharp figures, page count in range).
2. A script checks that every number in the report tables equals `experiments/summary.md`.
3. Both files open without error; placeholders are listed.
4. Demo script commands run start to finish on the real stack (timed).
5. Git steps handed to you (branch `docs/phase6-report`, exact files, messages, commands). You run git.

## Risks
| Risk | Handling |
|---|---|
| Missing names, course details, screenshots | visible placeholders, listed in the final message |
| Dashboard layout never checked in a browser | demo script marks it "verify once before presenting"; screenshots left to you |
| Report claims something the code does not do | each design claim traced to a doc or source file; unverifiable ones marked `[TO CONFIRM]` |
| Local `README.md` edit removed the course line | I will not use the course name until you confirm it |

## Out of scope
New features, coordinator election, multi-machine runs, real schedule download, writing text for you to submit under your name beyond editable drafts.

## Needed from you (not blocking the start)
Team names and GitHub users, course code and instructor name, dashboard screenshots (I will give the exact list), and a yes or no on the README course line.
