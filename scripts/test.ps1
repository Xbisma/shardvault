# Run every automated check: build, C++ unit tests, MPI scenarios, backend tests.
#   .\scripts\test.ps1          everything (about 5 minutes)
#   .\scripts\test.ps1 -Quick   skip the long MPI scenarios (faulttest, safetytest, cuttest, bridgetest)
[CmdletBinding()]
param([switch]$Quick)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$env:Path = "C:\msys64\ucrt64\bin;C:\Program Files\Microsoft MPI\Bin;" + $env:Path
$fail = 0

& "$root\scripts\build.ps1"; if ($LASTEXITCODE -ne 0) { exit 1 }

Write-Host "`n== C++ unit tests"
ctest --test-dir "$root\build" --output-on-failure; if ($LASTEXITCODE -ne 0) { $fail++ }

Write-Host "`n== MPI selftest (7 ranks, 16 MB, temporary data dir)"
$tmp = Join-Path $env:TEMP "shardvault_selftest"
if (Test-Path $tmp) { Remove-Item -Recurse -Force $tmp }
mpiexec -n 7 "$root\build\shardvault.exe" --data-dir $tmp selftest 16; if ($LASTEXITCODE -ne 0) { $fail++ }
Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue

Write-Host "`n== Experiment tools (Phase 5): parallel hashing == sequential; bench with 2 copies per chunk"
& "$root\build\sv_bench.exe" hash 16 4 1; if ($LASTEXITCODE -ne 0) { $fail++ }
$tmp = Join-Path $env:TEMP "shardvault_bench"
if (Test-Path $tmp) { Remove-Item -Recurse -Force $tmp }
mpiexec -n 7 "$root\build\shardvault.exe" --data-dir $tmp --replicas 2 bench 8 1; if ($LASTEXITCODE -ne 0) { $fail++ }
Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue

if ($Quick) {
  Write-Host "`n(-Quick: faulttest, safetytest, bridgetest and cuttest skipped)"
} else {
  Write-Host "`n== MPI faulttest (7 ranks: crashes, failure detection, automatic repair; about 20 s)"
  $tmp = Join-Path $env:TEMP "shardvault_faulttest"
  if (Test-Path $tmp) { Remove-Item -Recurse -Force $tmp }
  mpiexec -n 7 "$root\build\shardvault.exe" --data-dir $tmp faulttest 16; if ($LASTEXITCODE -ne 0) { $fail++ }
  Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue

  Write-Host "`n== Data safety (damaged metadata and copies, overwrites, fewer nodes, write quorum, strays; about 80 s)"
  & "$root\scripts\safetytest.ps1"; if ($LASTEXITCODE -ne 0) { $fail++ }

  Write-Host "`n== Dashboard bridge end-to-end (real cluster + FastAPI; about 40 s)"
  & "$root\scripts\bridgetest.ps1"; if ($LASTEXITCODE -ne 0) { $fail++ }

  Write-Host "`n== MPI cuttest (power cut of zones B and C with pre-copy off and on, compared; about 90 s)"
  & "$root\scripts\cuttest.ps1"; if ($LASTEXITCODE -ne 0) { $fail++ }
}

Write-Host "`n== Backend tests"
Push-Location "$root\dashboard\backend"
& .\.venv\Scripts\python -m pytest -q; if ($LASTEXITCODE -ne 0) { $fail++ }
Pop-Location

Write-Host "`n== Frontend (TypeScript build + lint + tests)"
Push-Location "$root\dashboard\frontend"
if (Test-Path node_modules) {
  # through cmd: npm writes its "notice" lines to stderr, which PowerShell would show as errors
  cmd /c "npm run build 2>&1"; if ($LASTEXITCODE -ne 0) { $fail++ }
  cmd /c "npm run lint 2>&1"; if ($LASTEXITCODE -ne 0) { $fail++ }
  cmd /c "npm test 2>&1"; if ($LASTEXITCODE -ne 0) { $fail++ }
} else { Write-Host "node_modules missing: run npm install in dashboard\frontend (docs\setup.md)" -ForegroundColor Yellow; $fail++ }
Pop-Location

if ($fail -eq 0) { Write-Host "`nALL CHECKS PASSED" -ForegroundColor Green; exit 0 }
Write-Host "`n$fail CHECK GROUP(S) FAILED" -ForegroundColor Red; exit 1
