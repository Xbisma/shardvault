# ShardVault: team guide (start here)

This guide takes you from an empty laptop to a running, tested ShardVault, one step at a time.
Do the parts in order the first time. It takes about **1 to 1.5 hours**, mostly waiting for downloads.

Contents

1. [What is ShardVault?](#1-what-is-shardvault)
2. [What you need before you start](#2-what-you-need-before-you-start)
3. [Terminals: which one to use](#3-terminals-which-one-to-use)
4. [Install the tools (one time)](#4-install-the-tools-one-time)
5. [Git and GitHub setup (one time)](#5-git-and-github-setup-one-time)
6. [Get the project (clone)](#6-get-the-project-clone)
7. [Set up the project (one time)](#7-set-up-the-project-one-time)
8. [Run the project](#8-run-the-project)
9. [Test the project](#9-test-the-project)
10. [Experiments and report (optional)](#10-experiments-and-report-optional)
11. [Daily Git workflow](#11-daily-git-workflow)
12. [Where things are in the project](#12-where-things-are-in-the-project)
13. [When something goes wrong](#13-when-something-goes-wrong)
14. [Words used in this project](#14-words-used-in-this-project)

---

## 1. What is ShardVault?

ShardVault is a small **cloud storage system**, like a mini Google Drive.

- When you save a file, it is cut into small pieces (**chunks**, 1 MB each).
- Every piece is saved **3 times**, on 3 different storage computers (**nodes**).
- The nodes are split into 3 groups called **zones** (A, B, C). Think of each zone as one electricity line. Every piece has one copy in each zone.
- If one node breaks, ShardVault notices within about 3 seconds and makes a new copy somewhere else, automatically.
- **The special idea:** in Pakistan, electricity is cut on a known schedule (load shedding). You can type that schedule into ShardVault. A few seconds **before** a zone loses power, ShardVault copies that zone's pieces to the zones that will stay on. So when the power goes, the data is already safe.

How it is built (you do not need to understand every detail):

| Part         | What it does                                                                                                                                                                  | Written in         |
| ------------ | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------ |
| **Core**     | 7 programs that talk to each other: 1 boss (the **coordinator**) and 6 storage **nodes**. They talk using **MPI**. The pieces are fingerprinted in parallel using **OpenMP**. | C++                |
| **Backend**  | A small web server that passes the dashboard's requests to the core.                                                                                                          | Python (FastAPI)   |
| **Frontend** | The **dashboard**: a web page where you upload files, crash nodes, schedule power cuts and watch what happens.                                                                | React (TypeScript) |

Everything runs on **one laptop**. Crashes and power cuts are pretend (the node just goes quiet), which makes it safe to demo.

---

## 2. What you need before you start

- A **Windows 10 or 11** laptop (the project is set up for Windows only).
- **Administrator rights** on the laptop (to install programs).
- About **6 GB of free disk space**.
- A **GitHub account**.
- **VS Code** (recommended): https://code.visualstudio.com/

---

## 3. Terminals: which one to use

Every command in this guide is for **Windows PowerShell**, unless it says otherwise.

How to open it:

- **Option A (recommended):** open the project folder in VS Code, then menu **Terminal → New Terminal**. The terminal at the bottom is PowerShell by default (check that the dropdown on the right of the terminal panel says `powershell`).
- **Option B:** press the Windows key, type `PowerShell`, press Enter.

Rules:

- Run commands **one line at a time** unless a block clearly belongs together. Lines starting with `#` are comments: you can skip them.
- When this guide says **"in the project folder"**, the terminal prompt must end with `\shardvault>` (for example `PS C:\Users\you\Projects\shardvault>`). Use `cd` to get there (step 6 shows how).
- After installing tools in step 4, **close every terminal and VS Code, then open them again**, so the new programs are found.

---

## 4. Install the tools (one time)

### 4.1 Allow PowerShell to run the project's scripts

The project has helper scripts (`.ps1` files). Windows blocks them by default. In PowerShell:

```powershell
Set-ExecutionPolicy -Scope CurrentUser RemoteSigned
```

Type `Y` and Enter if it asks. (This only affects your user account.)

### 4.2 Install the programs

In PowerShell, run these one by one. Accept the admin (UAC) pop-ups. If one says "already installed", that is fine.

```powershell
winget install --id Git.Git -e                # Git (version control)
winget install --id GitHub.cli -e             # gh (GitHub from the terminal)
winget install --id Microsoft.msmpi -e        # MS-MPI: runs the 7 programs together (mpiexec)
winget install --id MSYS2.MSYS2 -e            # MSYS2: gives us the C++ compiler (g++) with OpenMP
winget install --id OpenJS.NodeJS.LTS -e      # Node.js + npm (for the dashboard)
winget install --id Python.Python.3.14 -e     # Python (for the backend and the plots)
```

If `winget` is not recognised: open the Microsoft Store, search **App Installer**, install or update it, then try again.

### 4.3 Install the C++ compiler inside MSYS2

Still in PowerShell. The first two lines update MSYS2 (run them both; the first one may close itself half-way, that is normal):

```powershell
C:\msys64\usr\bin\bash.exe -lc "pacman -Syu --noconfirm"
C:\msys64\usr\bin\bash.exe -lc "pacman -Syu --noconfirm"
```

Then install the compiler and build tools (one long line):

```powershell
C:\msys64\usr\bin\bash.exe -lc "pacman -S --needed --noconfirm mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-libgomp mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-msmpi mingw-w64-ucrt-x86_64-gdb"
```

| Package          | Why we need it                                                                                     |
| ---------------- | -------------------------------------------------------------------------------------------------- |
| `gcc`            | the C++ compiler (`g++`)                                                                           |
| `libgomp`        | OpenMP (parallel threads). **Do not skip it**, or the build fails with `Could NOT find OpenMP_CXX` |
| `cmake`, `ninja` | build tools                                                                                        |
| `msmpi`          | lets `g++` use MS-MPI                                                                              |
| `gdb`            | debugger (optional, but useful)                                                                    |

### 4.4 Add the compiler to PATH

So that Windows finds `g++`, `cmake` and their DLLs:

```powershell
$p = [Environment]::GetEnvironmentVariable('Path','User')
[Environment]::SetEnvironmentVariable('Path', "$p;C:\msys64\ucrt64\bin", 'User')
```

(MS-MPI adds itself to PATH during its install.)

**Now close all terminals and VS Code, and open a new PowerShell.**

### 4.5 Check that everything is installed

Run each line. Each one must print a version, not an error:

```powershell
git --version        # git version 2.x
gh --version         # gh version 2.x
g++ --version        # g++ (Rev..., Built by MSYS2 project) 16.x or similar
cmake --version      # cmake version 3.x or 4.x
ninja --version      # 1.x
mpiexec -help        # first line: Microsoft MPI Startup Program [Version 10.1...]
node --version       # v22 or v24
npm --version        # 10 or 11 or newer
python --version     # Python 3.12 or newer
```

If one fails, see [section 13](#13-when-something-goes-wrong).

### 4.6 VS Code extensions (optional but helpful)

When you open the project in VS Code (step 6), it shows a pop-up: **"Do you want to install the recommended extensions?"**. Click **Install**. (C/C++, CMake, Python, ESLint, Prettier, GitLens, Markdown preview with diagrams.)

---

## 5. Git and GitHub setup (one time)

### 5.1 Tell Git who you are

Use **your own name** and the **email of your GitHub account**:

```powershell
git config --global user.name "Your Name"
git config --global user.email "you@example.com"
git config --global init.defaultBranch main
git config --global pull.rebase false
```

Check: `git config --global --list` shows your name and email.

### 5.2 Log in to GitHub from the terminal

```powershell
gh auth login
```

Answer the questions like this (use the arrow keys and Enter):

1. _Where do you use GitHub?_ → **GitHub.com**
2. _Preferred protocol?_ → **HTTPS**
3. _Authenticate Git with your GitHub credentials?_ → **Yes**
4. _How would you like to authenticate?_ → **Login with a web browser**
5. Copy the 8-character code it shows, press Enter, paste the code in the browser, click **Authorize**.

Check: `gh auth status` says `Logged in to github.com account <your-username>`.

---

## 6. Get the project (clone)

Pick a folder for your projects, for example `C:\Users\<you>\Projects`. **Avoid** OneDrive folders and paths with spaces.

```powershell
mkdir $HOME\Projects -ErrorAction SilentlyContinue
cd $HOME\Projects
gh repo clone Xbisma/shardvault
cd shardvault
```

If you get "Could not resolve to a Repository": you have not accepted the GitHub invitation yet (see step 2).

Open it in VS Code:

```powershell
code .
```

From now on, use the VS Code terminal (**Terminal → New Terminal**). It opens in the project folder.

---

## 7. Set up the project (one time)

All commands in this section run **in the project folder** (the `shardvault` folder), unless a `cd` says otherwise.

### 7.1 Build the C++ core

```powershell
.\scripts\build.ps1
```

Takes about 1 minute the first time. The last line should be like `[NN/NN] Linking CXX executable shardvault.exe`, with no red errors. The programs are created in the `build\` folder.

> The first time you run an MPI program, Windows Firewall may ask about `mpiexec` or `smpd`. Click **Allow** (private networks is enough).

### 7.2 Backend (Python): create its private environment and install its libraries

```powershell
cd dashboard\backend
python -m venv .venv
.\.venv\Scripts\python -m pip install -r requirements.txt
cd ..\..
```

This installs FastAPI, Uvicorn, python-multipart, httpx and pytest into `dashboard\backend\.venv` (only for this project).

### 7.3 Frontend (React): install its packages

```powershell
cd dashboard\frontend
npm install
cd ..\..
```

Takes 1 to 3 minutes. Warnings ("npm WARN", "notice") are normal; red **ERR!** lines are not.

### 7.4 (Optional) Python environments for the experiments and the report

Only needed if you will re-run the experiments or rebuild the report (section 10):

```powershell
python -m venv experiments\.venv
experiments\.venv\Scripts\python -m pip install -r experiments\requirements.txt

python -m venv report\.venv
report\.venv\Scripts\python -m pip install -r report\requirements.txt
```

### 7.5 Quick check that the setup works

```powershell
.\scripts\run_cluster.ps1 selftest 16
```

After a few seconds the last line must say **`SELFTEST PASSED`**. If yes, your setup is done.

---

## 8. Run the project

There are three ways to see ShardVault working. Start with **8.1 (the dashboard)**: it is the nicest.

### 8.1 The dashboard (everything at once)

In the project folder:

```powershell
.\scripts\start_dashboard.ps1
```

This opens **three new PowerShell windows** and then your browser:

| Window title       | What runs there                            | Address                    |
| ------------------ | ------------------------------------------ | -------------------------- |
| ShardVault cluster | the 7 MPI programs (coordinator + 6 nodes) | bridge on `127.0.0.1:7070` |
| ShardVault API     | the backend (FastAPI)                      | http://localhost:8000      |
| ShardVault UI      | the frontend (React dev server)            | http://localhost:5173      |

The browser opens **http://localhost:5173** after about 4 seconds. If the page says it cannot reach the coordinator, wait 5 to 10 seconds; it reconnects by itself.

**Leave the three windows open** while you use the dashboard. To stop everything: close the three windows (or type `quit` in the cluster window, then close the other two).

**Try this in the dashboard** (about 5 minutes):

1. **Upload:** in **Files**, drop any file on _Upload a file_. Every lit window in the city is one stored chunk; **Copies that will stay on** shows every chunk with 3+ copies. _Show in the city_ points out the chunks of one file.
2. **Crash a node:** click **Crash** under node 3. Its house goes dark. After about 3 seconds the system counts it as lost and copies its chunks elsewhere (the flying parcels). Click **Restart** to bring it back.
3. **Power cut with pre-copy ON:** drag the yellow handle left of the sky to **10 s**. In **Planned power cuts**, plan zone **B**, starts in **15** s, lasts **20** s; then the same for zone **C** (or click in the sky above a zone). After about 5 s the parcels fly, then the headline says _Its files are already safe elsewhere_. At the cut both zones go dark. No node counts as lost. Download your file during the cut: it works.
4. **Power cut with pre-copy OFF:** switch **Copy ahead of cuts** off and plan the same two cuts. Now the nodes just go silent and count as lost 2 to 3 s after the cut, and _Time on a single copy_ grows. This is what ShardVault avoids when the feature is on.
5. **Delete** the file (_Delete_, then _Delete for good_). **Restart simulation** brings all nodes and zones back and clears the plan; it keeps your files.

The full presenter version, with timings, is in [docs/demo-script.md](demo-script.md).

#### Running the three parts by hand (if you want to see each one)

Open **three** terminals (in VS Code: the **+** button in the terminal panel), all in the project folder:

```powershell
# Terminal 1: the cluster with the bridge
$env:Path = "C:\msys64\ucrt64\bin;C:\Program Files\Microsoft MPI\Bin;" + $env:Path
mpiexec -n 7 build\shardvault.exe --bridge 7070
```

```powershell
# Terminal 2: the backend
cd dashboard\backend
.\.venv\Scripts\python -m uvicorn app.main:app --reload --port 8000
# check: open http://localhost:8000/health in the browser; http://localhost:8000/docs lists every API endpoint
```

```powershell
# Terminal 3: the frontend
cd dashboard\frontend
npm run dev
# then open http://localhost:5173
```

Stop each with **Ctrl+C** (in terminal 1 you can also type `quit`).

In VS Code you can start the same things with **Ctrl+Shift+P → "Tasks: Run Task"** → `core: build`, `core: run cluster (7 ranks)`, `backend: run`, `frontend: dev`.

### 8.2 The command-line shell (no browser)

```powershell
.\scripts\run_cluster.ps1
```

You get a `sv>` prompt. Try (use a real file path on your laptop):

```
sv> help
sv> put C:\Users\<you>\Downloads\some-file.pdf
sv> ls
sv> status
sv> nodes
sv> crash 3
sv> wait 5
sv> nodes
sv> health
sv> restore 3
sv> get some-file.pdf C:\Users\<you>\Downloads\copy.pdf
sv> rm some-file.pdf
sv> quit
```

| Command                         | What it does                                        |
| ------------------------------- | --------------------------------------------------- |
| `put <path> [name]`             | store a file                                        |
| `get <name> <out>`              | download a stored file to `<out>`                   |
| `rm <name>`                     | delete a stored file                                |
| `ls`                            | list stored files                                   |
| `status`                        | how many chunks each node holds, by zone            |
| `nodes`                         | each node's state (ALIVE / LEAVING / OFF / DEAD)    |
| `health`                        | copies, repairs, protection, chunk-seconds          |
| `crash <1-6>` / `restore <1-6>` | pretend a node breaks / comes back                  |
| `cut B in 15 for 20`            | schedule a power cut of zone B in 15 s for 20 s     |
| `cuts` / `uncut <id>`           | show the schedule / remove a cut                    |
| `precopy on` / `precopy off`    | turn the "copy before the cut" feature on or off    |
| `lead 10`                       | start copying 10 s before a cut                     |
| `power B off` / `power B on`    | cut or restore a zone right now                     |
| `wait <s>`                      | let time pass (heartbeats and repairs keep running) |
| `quit`                          | stop the cluster                                    |

You can also give one command directly, for example `.\scripts\run_cluster.ps1 ls`. Your files are kept in the `data\` folder between runs. To start from empty: `Remove-Item -Recurse -Force data` (the folder is not in Git).

### 8.3 Ready-made demos (they run by themselves)

```powershell
.\scripts\demo_failure.ps1     # a node crashes, is detected and repaired, then restored
.\scripts\demo_blackout.ps1    # a power cut of zones B and C, with pre-copy ON and then OFF (about 90 s)
```

Read the printed `health` and event lines; `demo_blackout.ps1` ends with `Downloaded copy identical to original: True`.

---

## 9. Test the project

All commands **in the project folder**. You do not need to type any input: each test makes its own test files and cleans up.

### 9.1 Everything at once (do this before every pull request)

```powershell
.\scripts\test.ps1
```

Takes **about 5 minutes**. It runs, in order:

| Step               | What it checks                                                                                       | You should see                            |
| ------------------ | ---------------------------------------------------------------------------------------------------- | ----------------------------------------- |
| Build              | the C++ code compiles                                                                                | no errors                                 |
| C++ unit tests (6) | SHA-256, chunk storage, failure detector, repair planner, schedule, bridge                           | `100% tests passed`                       |
| MPI selftest       | upload, 3 copies in 3 zones, download, damaged copy detected                                         | `SELFTEST PASSED`                         |
| Experiment tools   | parallel hashing equals normal hashing; a small benchmark                                            | `BENCH PASSED`                            |
| MPI faulttest      | 6 failure scenarios (crashes, zone loss, crash during upload, machine freeze, failed upload cleanup) | `FAULTTEST PASSED`                        |
| Data safety        | damaged metadata and copies, overwrites, fewer nodes, write quorum, leftover files                   | `SAFETYTEST PASSED`                       |
| Bridge end-to-end  | real cluster driven through the backend                                                              | `7 passed`, `coordinator stopped cleanly` |
| MPI cuttest        | a power cut with pre-copy off and on, compared                                                       | `CUTTEST PASSED`                          |
| Backend tests      | every API endpoint (with a fake coordinator)                                                         | `20 passed`                               |
| Frontend           | TypeScript build and lint                                                                            | no errors                                 |

The very last line must be green: **`ALL CHECKS PASSED`**. If it says `N CHECK GROUP(S) FAILED`, scroll up to the first red line.

Faster version (skips the four long ones: faulttest, safety test, bridge test and cuttest):

```powershell
.\scripts\test.ps1 -Quick
```

### 9.2 One part at a time

```powershell
# C++ unit tests only (after .\scripts\build.ps1)
$env:Path = "C:\msys64\ucrt64\bin;C:\Program Files\Microsoft MPI\Bin;" + $env:Path
ctest --test-dir build --output-on-failure

# MPI tests (each prints ... PASSED at the end)
.\scripts\run_cluster.ps1 selftest 64       # 64 MB upload/download/damage check
.\scripts\run_cluster.ps1 faulttest 16      # crash and repair scenarios (about 25 s)
.\scripts\cuttest.ps1                       # power cut off vs on (about 90 s)
.\scripts\bridgetest.ps1                    # real cluster + backend (about 40 s)

# Backend tests only
cd dashboard\backend
.\.venv\Scripts\python -m pytest -q         # 20 passed
cd ..\..

# Frontend checks only
cd dashboard\frontend
npm run build
npm run lint
npm test
cd ..\..
```

> `test.ps1`, `cuttest.ps1` and `bridgetest.ps1` use temporary data folders. `run_cluster.ps1 selftest` / `faulttest` use your normal `data\` folder (they may leave test files there); delete it afterwards with `Remove-Item -Recurse -Force data` if you want a clean store.

---

## 10. Experiments and report (optional)

You only need this to **re-measure** the results or **rebuild** the report. The final results are already in the repository.

- Results: `experiments\summary.md` (all tables), `experiments\e1` … `e5` (CSV files and plots).
- Report: `report\ShardVault_Report.docx`. Slides: `report\ShardVault_Slides.pptx`. Demo script: `docs\demo-script.md`.

Re-run the experiments (needs step 7.4):

```powershell
.\scripts\experiments.ps1 -Quick -Out "$env:TEMP\exp"    # smoke check, about 4 minutes, does not touch the real results
.\scripts\experiments.ps1                                # the real run: about 30-40 minutes
```

For the real run: **plug in the charger**, close other programs and do not use the laptop meanwhile. The script refuses to run on battery or with uncommitted changes in `core\`, because the numbers would not be fair.

Rebuild the report and slides after new results (needs step 7.4):

```powershell
report\.venv\Scripts\python report\make_tables.py       # reads the results, checks them against the CSV files
report\.venv\Scripts\python report\make_figures.py      # diagrams and plots into report\figures
report\.venv\Scripts\python report\build_report.py      # writes report\ShardVault_Report.docx
report\.venv\Scripts\python report\build_slides.py      # writes report\ShardVault_Slides.pptx
report\.venv\Scripts\python report\check_report.py      # must print "report tables match summary.md"
```

> If you edit the `.docx` or `.pptx` by hand in Word or PowerPoint, running the build scripts again **overwrites** your changes. Make text changes in `build_report.py` / `build_slides.py`, or stop using the scripts once you start editing by hand (agree on this as a team).

---

## 11. Daily Git workflow

Rules of the team (from [team.md](team.md)):

- **Never push directly to `main`.** Every change goes through a branch and a pull request (PR).
- Branch names: `feat/<area>-<topic>`, with area `core`, `omp`, `api`, `ui`, `docs` or `exp`. Example: `feat/ui-node-colours`.
- Commit messages use [Conventional Commits](https://www.conventionalcommits.org/): `feat(ui): ...`, `fix(core): ...`, `docs: ...`, `test: ...`, `chore: ...`.
- If you change how something works, update the matching file in `docs/` in the same PR, and add a short entry to `docs/progress-log.md` at the end of your work session.

### 11.1 Start a piece of work

```powershell
git checkout main
git pull
git checkout -b feat/ui-my-change
```

### 11.2 Save your work (as often as you like)

```powershell
git status                      # see what changed
git add <file1> <file2>         # choose the files (avoid "git add ." if you are not sure what is in it)
git commit -m "feat(ui): show zone names on the node cards"
```

Never commit: `build\`, `data\`, `.venv\`, `node_modules\`, `.env` files, passwords or keys. (`build\`, `data\`, `.venv\` and `node_modules\` are already ignored by Git.)

### 11.3 Share it and open a pull request

```powershell
.\scripts\test.ps1              # must end with ALL CHECKS PASSED
git push -u origin HEAD         # the first push of a new branch
gh pr create --fill             # opens a pull request (or do it on github.com)
```

Then ask a teammate to review. After approval, the PR is merged with **Squash and merge** on GitHub. Afterwards:

```powershell
git checkout main
git pull
git branch -d feat/ui-my-change     # delete your local branch
```

### 11.4 Useful Git commands

| Command                       | What it does                                                      |
| ----------------------------- | ----------------------------------------------------------------- |
| `git status`                  | what changed, which branch you are on                             |
| `git log --oneline -10`       | the last 10 commits                                               |
| `git diff`                    | the exact changes not yet added                                   |
| `git pull`                    | get the latest changes of your current branch                     |
| `git checkout <branch>`       | switch branch (commit or stash your changes first)                |
| `git stash` / `git stash pop` | put changes aside / bring them back                               |
| `gh pr list` / `gh pr view`   | see pull requests                                                 |
| `git restore <file>`          | **throw away** your changes to a file (careful: cannot be undone) |

**Merge conflict?** Git marks the file with `<<<<<<<`, `=======`, `>>>>>>>`. Open it in VS Code, click _Accept Current / Incoming / Both_ for each block, save, then `git add <file>` and `git commit`. Ask in the group if unsure.

---

## 12. Where things are in the project

```
shardvault/
├─ core/                 the C++ engine (MPI + OpenMP)
│  ├─ include/shardvault/   headers: config.hpp (all constants), protocol.hpp (MPI messages), ...
│  ├─ src/                  coordinator.cpp (the boss), storage_node.cpp (a node), bridge.cpp, main.cpp
│  ├─ tests/                the 6 C++ unit tests
│  └─ third_party/          small libraries copied into the repo (JSON, SHA-256)
├─ dashboard/
│  ├─ backend/           FastAPI: app/main.py (endpoints), app/bridge.py (talks to the coordinator), tests/
│  └─ frontend/          React dashboard: src/App.tsx, src/components/
├─ scripts/              build.ps1, run_cluster.ps1, test.ps1, start_dashboard.ps1, demos, experiments.ps1
├─ experiments/          results of E1-E5 (CSV, plots, summary.md) and plot.py
├─ report/               report and slides (.docx, .pptx) and the scripts that build them
├─ docs/                 all documentation (see below)
├─ build/                created by the build (not in Git)
└─ data/                 your stored chunks when you run the cluster (not in Git)
```

Documentation to read next:

| File                               | Read it when you want to know                                  |
| ---------------------------------- | -------------------------------------------------------------- |
| [architecture.md](architecture.md) | how the parts fit together                                     |
| [protocol.md](protocol.md)         | the exact MPI messages, bridge commands and REST endpoints     |
| [decisions.md](decisions.md)       | why something is built the way it is                           |
| [testing.md](testing.md)           | what every test and experiment checks, and the results         |
| [demo.md](demo.md)                 | a longer hands-on tour (also: how to damage a copy on purpose) |
| [demo-script.md](demo-script.md)   | the 6-minute presentation demo                                 |
| [setup.md](setup.md)               | the short setup reference                                      |
| [team.md](team.md)                 | who owns what, phases, Git rules                               |
| [progress-log.md](progress-log.md) | what was done in every work session                            |

Suggested order to read the code: `config.hpp` → `protocol.hpp` → `health_tracker.hpp` → `repair_planner.hpp` → `storage_node.cpp` → `coordinator.cpp` (`poll_events`, `put_file`, `get_file`).

---

## 13. When something goes wrong

| Problem                                                                                        | Fix                                                                                                                                |
| ---------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------- |
| `running scripts is disabled on this system`                                                   | run step 4.1 (`Set-ExecutionPolicy -Scope CurrentUser RemoteSigned`)                                                               |
| `winget` not recognised                                                                        | install/update **App Installer** from the Microsoft Store                                                                          |
| `g++`, `cmake` or `ninja` not recognised                                                       | step 4.4 not done, or the terminal was not reopened. Close VS Code and all terminals, open again                                   |
| `mpiexec` not recognised                                                                       | reinstall MS-MPI (step 4.2); check that `C:\Program Files\Microsoft MPI\Bin` is in PATH                                            |
| `Could NOT find OpenMP_CXX` or `cannot find -lgomp`                                            | install `libgomp` (step 4.3), then delete the `build` folder and run `.\scripts\build.ps1` again                                   |
| The program starts and then complains about a missing DLL (`libgomp-1.dll`, `libstdc++-6.dll`) | `C:\msys64\ucrt64\bin` is not in PATH (step 4.4)                                                                                   |
| Firewall pop-up for `mpiexec` / `smpd`                                                         | click **Allow**                                                                                                                    |
| `python` opens the Microsoft Store                                                             | Settings → Apps → Advanced app settings → **App execution aliases** → turn off the two `python` entries; reopen the terminal       |
| Backend: `No module named uvicorn` / `fastapi`                                                 | step 7.2 not done, or you used `python` instead of `.\.venv\Scripts\python`                                                        |
| Frontend: `vite is not recognized`                                                             | run `npm install` in `dashboard\frontend` (step 7.3)                                                                               |
| `port 7070 is already in use`                                                                  | an old cluster is still running: close its window (or type `quit` in it). Or start with `.\scripts\start_dashboard.ps1 -Port 7071` |
| Port 8000 or 5173 in use                                                                       | close the old API / UI windows. To see who uses a port: `netstat -ano \| findstr :8000`                                            |
| Dashboard says it cannot reach the coordinator                                                 | the cluster window was closed or crashed. Close all three windows and run `.\scripts\start_dashboard.ps1` again                    |
| Everything is very slow, or tests time out                                                     | plug in the charger and close heavy programs; Windows slows down programs on battery                                               |
| `gh repo clone` says the repository is not found                                               | accept the GitHub invitation (step 2), then `gh auth status`                                                                       |
| `git push` is rejected                                                                         | someone pushed first: `git pull`, fix any conflict, push again                                                                     |
| A test fails and you do not know why                                                           | copy the red lines and the 20 lines before them into the group chat                                                                |

---

## 14. Words used in this project

| Word                                   | Simple meaning                                                                                             |
| -------------------------------------- | ---------------------------------------------------------------------------------------------------------- |
| **Chunk**                              | a 1 MB piece of a file                                                                                     |
| **Node**                               | one storage program (there are 6); it keeps chunks in a folder `data\node_<n>\`                            |
| **Coordinator**                        | the boss program (rank 0); it knows which chunk is where and gives the orders                              |
| **Rank**                               | the number MPI gives each program: 0 = coordinator, 1 to 6 = nodes                                         |
| **Zone**                               | a group of 2 nodes on the same electricity line: A = nodes 1-2, B = 3-4, C = 5-6                           |
| **Replica / copy**                     | one saved copy of a chunk; every chunk has 3                                                               |
| **Quorum (W=2, R=2)**                  | a save counts as done when 2 of the 3 nodes confirm it; a read asks 2 copies                               |
| **Heartbeat**                          | a "I am alive" message each node sends every second                                                        |
| **DEAD**                               | a node that has been quiet for more than 3 seconds                                                         |
| **Repair**                             | making a new copy when one was lost                                                                        |
| **LEAVING / OFF**                      | a node in a zone that will lose power soon / that has no power now                                         |
| **Pre-copy (pre-emptive replication)** | copying chunks away from a zone **before** its scheduled power cut                                         |
| **Lead time**                          | how many seconds before the cut the copying starts                                                         |
| **Trimming**                           | removing the extra copies after the power is back                                                          |
| **SHA-256**                            | a fingerprint of a chunk; if one byte changes, the fingerprint changes. It is also the chunk's name        |
| **MPI**                                | a standard way for separate programs to send messages to each other                                        |
| **OpenMP**                             | a standard way to use several CPU cores at once inside one program                                         |
| **Bridge**                             | the small network link (port 7070) between the backend and the coordinator                                 |
| **At-risk chunk-seconds**              | how long chunks spent with fewer than 2 powered copies (lower is better); the main number of experiment E1 |
