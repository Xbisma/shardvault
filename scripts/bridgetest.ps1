# End-to-end test of the dashboard bridge with a REAL cluster (7 MPI ranks), about 1 minute.
# Starts the coordinator with --bridge on a temporary data folder, runs
# dashboard\backend\tests\e2e\test_e2e.py through the FastAPI app, and checks that the coordinator
# stops cleanly (exit code 0) after the bridge op `shutdown`.
#   .\scripts\bridgetest.ps1 [-Port 7071]
[CmdletBinding()]
param([int]$Port = 7071)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$env:Path = "C:\msys64\ucrt64\bin;C:\Program Files\Microsoft MPI\Bin;" + $env:Path
$exe = "$root\build\shardvault.exe"
if (-not (Test-Path $exe)) { & "$root\scripts\build.ps1"; if ($LASTEXITCODE -ne 0) { exit 1 } }

$tmp = Join-Path $env:TEMP "shardvault_bridgetest"
if (Test-Path $tmp) { Remove-Item -Recurse -Force $tmp }
New-Item -ItemType Directory $tmp | Out-Null
$stdin = Join-Path $tmp "stdin.txt"; New-Item -ItemType File $stdin | Out-Null   # empty: the end of stdin must not stop the coordinator
$data = Join-Path $tmp "data"
$log = Join-Path $tmp "cluster.log"

Write-Host "starting the cluster with --bridge $Port (log: $log)"
$proc = Start-Process mpiexec -ArgumentList @('-n', '7', $exe, '--data-dir', $data, '--bridge', $Port) `
  -RedirectStandardInput $stdin -RedirectStandardOutput $log -RedirectStandardError "$tmp\cluster.err" `
  -PassThru -NoNewWindow
$null = $proc.Handle   # keeps the handle open so ExitCode is readable after the process ends

$ready = $false
for ($i = 0; $i -lt 60 -and -not $ready; $i++) {
  Start-Sleep -Milliseconds 250
  if ($proc.HasExited) { break }
  try { $c = New-Object Net.Sockets.TcpClient('127.0.0.1', $Port); $c.Close(); $ready = $true } catch { }
}
if (-not $ready) {
  Write-Host "the bridge did not come up:" -ForegroundColor Red
  Get-Content $log, "$tmp\cluster.err" -ErrorAction SilentlyContinue | Select-Object -Last 20
  if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force }
  exit 1
}

$rc = 0
Push-Location "$root\dashboard\backend"
try {
  $env:SHARDVAULT_E2E = "1"
  $env:SHARDVAULT_BRIDGE = "127.0.0.1:$Port"
  $env:SHARDVAULT_E2E_DATA = $data
  & .\.venv\Scripts\python -m pytest -m e2e tests/e2e -v -p no:cacheprovider
  if ($LASTEXITCODE -ne 0) { $rc = 1 }
} finally {
  Pop-Location
  Remove-Item Env:SHARDVAULT_E2E, Env:SHARDVAULT_BRIDGE, Env:SHARDVAULT_E2E_DATA -ErrorAction SilentlyContinue
}

if ($proc.WaitForExit(20000)) {
  if ($proc.ExitCode -ne 0) { Write-Host "coordinator exit code $($proc.ExitCode), expected 0" -ForegroundColor Red; $rc = 1 }
  else { Write-Host "coordinator stopped cleanly (exit code 0)" }
} else {
  Write-Host "the coordinator did not stop after 'shutdown'" -ForegroundColor Red
  Stop-Process -Id $proc.Id -Force
  $rc = 1
}
if ($rc -ne 0) { Write-Host "--- cluster log (last lines)"; Get-Content $log -ErrorAction SilentlyContinue | Select-Object -Last 25 }
else { Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue }
if ($rc -eq 0) { Write-Host "BRIDGE END-TO-END PASSED" -ForegroundColor Green } else { Write-Host "BRIDGE END-TO-END FAILED" -ForegroundColor Red }
exit $rc
