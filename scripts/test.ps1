# Run every automated check: build, C++ unit tests, MPI scenarios, backend tests.
#   .\scripts\test.ps1          everything (about 3 minutes)
#   .\scripts\test.ps1 -Quick   skip the long MPI scenarios (faulttest and cuttest)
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

if ($Quick) {
  Write-Host "`n(-Quick: faulttest and cuttest skipped)"
} else {
  Write-Host "`n== MPI faulttest (7 ranks: crashes, failure detection, automatic repair; about 20 s)"
  $tmp = Join-Path $env:TEMP "shardvault_faulttest"
  if (Test-Path $tmp) { Remove-Item -Recurse -Force $tmp }
  mpiexec -n 7 "$root\build\shardvault.exe" --data-dir $tmp faulttest 16; if ($LASTEXITCODE -ne 0) { $fail++ }
  Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue

  Write-Host "`n== MPI cuttest (power cut of zones B and C with pre-copy off and on, compared; about 90 s)"
  & "$root\scripts\cuttest.ps1"; if ($LASTEXITCODE -ne 0) { $fail++ }
}

Write-Host "`n== Backend tests"
Push-Location "$root\dashboard\backend"
& .\.venv\Scripts\python -m pytest -q; if ($LASTEXITCODE -ne 0) { $fail++ }
Pop-Location

if ($fail -eq 0) { Write-Host "`nALL CHECKS PASSED" -ForegroundColor Green; exit 0 }
Write-Host "`n$fail CHECK GROUP(S) FAILED" -ForegroundColor Red; exit 1
