# Starts everything for the dashboard in three windows and opens the browser:
#   1. the cluster (7 MPI ranks) with the bridge on 127.0.0.1:<Port>; its sv> shell keeps working
#   2. the FastAPI backend on http://127.0.0.1:8000
#   3. the React dev server on http://localhost:5173
#   .\scripts\start_dashboard.ps1 [-DataDir data] [-Port 7070] [-NoBrowser]
# Close the windows (or type 'quit' in the cluster window) to stop.
[CmdletBinding()]
param([string]$DataDir = "data", [int]$Port = 7070, [switch]$NoBrowser)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$env:Path = "C:\msys64\ucrt64\bin;C:\Program Files\Microsoft MPI\Bin;" + $env:Path

if (-not (Test-Path "$root\build\shardvault.exe")) { & "$root\scripts\build.ps1"; if ($LASTEXITCODE -ne 0) { exit 1 } }
if (-not (Test-Path "$root\dashboard\backend\.venv\Scripts\python.exe")) {
  Write-Host "backend venv missing: see docs\setup.md (python -m venv .venv; pip install -r requirements.txt)" -ForegroundColor Red; exit 1
}
if (-not (Test-Path "$root\dashboard\frontend\node_modules")) {
  Write-Host "installing frontend packages (npm install)..."
  Push-Location "$root\dashboard\frontend"; npm install; Pop-Location
}
if (-not [IO.Path]::IsPathRooted($DataDir)) { $DataDir = Join-Path $root $DataDir }

$busy = $null
try { $busy = New-Object Net.Sockets.TcpClient('127.0.0.1', $Port); $busy.Close() } catch { }
if ($busy) { Write-Host "port $Port is already in use (another cluster running?). Use -Port." -ForegroundColor Red; exit 1 }

$mpath = "`$env:Path = 'C:\msys64\ucrt64\bin;C:\Program Files\Microsoft MPI\Bin;' + `$env:Path"
Start-Process powershell -ArgumentList '-NoExit', '-Command', "$mpath; `$Host.UI.RawUI.WindowTitle = 'ShardVault cluster'; Set-Location '$root'; mpiexec -n 7 build\shardvault.exe --data-dir '$DataDir' --bridge $Port"
Start-Process powershell -ArgumentList '-NoExit', '-Command', "`$Host.UI.RawUI.WindowTitle = 'ShardVault API'; Set-Location '$root\dashboard\backend'; `$env:SHARDVAULT_BRIDGE = '127.0.0.1:$Port'; .\.venv\Scripts\python -m uvicorn app.main:app --port 8000"
Start-Process powershell -ArgumentList '-NoExit', '-Command', "`$Host.UI.RawUI.WindowTitle = 'ShardVault UI'; Set-Location '$root\dashboard\frontend'; npm run dev"

Write-Host "cluster (bridge on $Port), API on :8000 and UI on :5173 are starting in 3 windows."
if (-not $NoBrowser) { Start-Sleep -Seconds 4; Start-Process "http://localhost:5173" }
else { Write-Host "open http://localhost:5173" }
