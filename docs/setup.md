# Environment Setup (Windows, native)

Every team member follows these steps once. Tested on Windows 11 on 2026-12-20.

## 1. Install the tools

Open **PowerShell** and run:

```powershell
winget install --id Microsoft.msmpi -e      # MPI runtime (mpiexec), v10.1
winget install --id MSYS2.MSYS2 -e          # gives us g++ with OpenMP
winget install --id GitHub.cli -e           # gh, for GitHub
winget install --id Git.Git -e              # if Git is not installed
winget install --id OpenJS.NodeJS.LTS -e    # if Node is not installed
winget install --id Python.Python.3.14 -e   # if Python is not installed
```

Accept the admin (UAC) prompts.

## 2. Install the compiler toolchain inside MSYS2

```powershell
# Run twice: the first run updates MSYS2 itself, the second updates everything else
C:\msys64\usr\bin\bash.exe -lc "pacman -Syu --noconfirm"
C:\msys64\usr\bin\bash.exe -lc "pacman -Syu --noconfirm"

C:\msys64\usr\bin\bash.exe -lc "pacman -S --needed --noconfirm mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-libgomp mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-msmpi mingw-w64-ucrt-x86_64-gdb"
```

> **Do not skip `libgomp`.** It is the OpenMP runtime. Without it, CMake fails with
> `Could NOT find OpenMP_CXX` and the linker shows `cannot find -lgomp`.

| Package | What it gives |
|---|---|
| `gcc` | g++ (C++17) compiler |
| `libgomp` | OpenMP runtime (`-fopenmp`) |
| `cmake`, `ninja` | build system |
| `msmpi` | `mpi.h` + `libmsmpi.dll.a`, which let g++ use MS-MPI |
| `gdb` | debugger |

## 3. Add MSYS2 to PATH

```powershell
$p = [Environment]::GetEnvironmentVariable('Path','User')
[Environment]::SetEnvironmentVariable('Path', "$p;C:\msys64\ucrt64\bin", 'User')
```

The MS-MPI installer adds `C:\Program Files\Microsoft MPI\Bin\` by itself.
**Restart VS Code and all terminals** so they see the new PATH.

Check that everything is found:

```powershell
g++ --version      # GNU 16.x
cmake --version    # 4.x
ninja --version
mpiexec -help      # Microsoft MPI Startup Program 10.1
gh --version
```

## 4. Clone and build

```powershell
gh auth login                       # one time; choose GitHub.com, HTTPS, browser
gh repo clone <owner>/shardvault
cd shardvault

.\scripts\build.ps1                 # configure + build the C++ core
.\scripts\run_cluster.ps1           # mpiexec -n 7 build\shardvault.exe
```

Check that everything works end to end:

```powershell
.\scripts\test.ps1                      # build + unit tests + MPI selftest + backend tests
.\scripts\run_cluster.ps1 selftest 64   # expect "SELFTEST PASSED"
```

Try the shell (chunks and metadata go to the git-ignored `data\` folder):

```
.\scripts\run_cluster.ps1
sv> put C:\path\to\report.pdf
sv> ls
sv> status
sv> get report.pdf C:\path\to\copy.pdf
sv> quit
```

## 5. Dashboard backend (FastAPI)

```powershell
cd dashboard\backend
python -m venv .venv
.\.venv\Scripts\python -m pip install -r requirements.txt
.\.venv\Scripts\python -m pytest              # 20 passed (no cluster needed)
.\.venv\Scripts\python -m uvicorn app.main:app --reload --port 8000
# open http://localhost:8000/health  ->  {"status":"ok",...}
```

## 6. Dashboard frontend (React + Vite)

```powershell
cd dashboard\frontend
npm install
npm run build      # TypeScript check + production build
npm run lint
npm test           # counting and wording, without a browser
npm run dev        # http://localhost:5173 (the dashboard; needs the cluster and the backend, see below)
```

## 6b. Run the whole dashboard

```powershell
.\scripts\start_dashboard.ps1      # three windows: cluster with --bridge, FastAPI :8000, Vite :5173; opens the browser
```
The API reads the bridge address from `SHARDVAULT_BRIDGE` (default `127.0.0.1:7070`) and keeps uploads and downloads in
`%TEMP%\shardvault_transfers` (`SHARDVAULT_TRANSFER_DIR`). The API and the coordinator must run on the same machine.

## 6c. Experiments (Phase 5)

```powershell
py -3 -m venv experiments\.venv                                    # one time
experiments\.venv\Scripts\python -m pip install -r experiments\requirements.txt   # matplotlib
.\scripts\experiments.ps1 -Quick     # smoke check, about 4 min, write to a temp folder with -Out "$env:TEMP\exp"
.\scripts\experiments.ps1            # the real run: about 40 min, plug the laptop in and close other programs
```
Results: `experiments\e1` to `e5` (`results.csv`, `*.png`), `experiments\summary.md`, `experiments\env.txt`.
Full console logs are in `experiments\logs` (git-ignored). `-Only E1,E5` and `-Runs 3` limit the work.

## 7. VS Code

Open the repo folder. VS Code offers to install the recommended extensions from
`.vscode/extensions.json`; accept. Useful tasks (`Ctrl+Shift+P` → *Run Task*):
`core: build` (also `Ctrl+Shift+B`), `core: run cluster (7 ranks)`, `backend: run`, `frontend: dev`.

## Troubleshooting

| Symptom | Fix |
|---|---|
| `Could NOT find OpenMP_CXX` / `cannot find -lgomp` | install `mingw-w64-ucrt-x86_64-libgomp` (step 2) |
| `g++` / `cmake` not recognized | PATH not updated, or terminal not restarted (step 3) |
| `mpiexec` not recognized | reinstall MS-MPI; check `C:\Program Files\Microsoft MPI\Bin` is in PATH |
| Exe starts then fails with a missing DLL | `C:\msys64\ucrt64\bin` must be in PATH (it holds `libgomp-1.dll`, `libstdc++-6.dll`) |
| Firewall popup on first `mpiexec` | allow on private networks (MPI uses local sockets) |
