# Watch ShardVault survive a node failure: store a file, crash node 3, watch it get
# detected and repaired, download the file, restore the node. Takes about 15 seconds.
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$work = Join-Path $env:TEMP 'shardvault_demo'
if (Test-Path $work) { Remove-Item -Recurse -Force $work }
New-Item -ItemType Directory $work | Out-Null

$src = Join-Path $work 'report.bin'
$out = Join-Path $work 'report_copy.bin'
$bytes = New-Object byte[] 10000000
(New-Object Random 1).NextBytes($bytes)
[IO.File]::WriteAllBytes($src, $bytes)

$script = Join-Path $work 'demo.txt'
@"
# 1. store a 10 MB file: every chunk goes to one node in each zone
put "$src" report.bin
status
# 2. node 3 (zone B) fails
crash 3
wait 5
nodes
health
# 3. the file is still readable and uploads still work
get report.bin "$out"
# 4. the node comes back
restore 3
wait 2
nodes
health
"@ | Set-Content -Encoding ascii $script

& "$root\scripts\run_cluster.ps1" --data-dir $work --script $script
$rc = $LASTEXITCODE
Write-Host ""
Write-Host "Downloaded copy identical to original: $((Get-FileHash $src).Hash -eq (Get-FileHash $out).Hash)"
Write-Host "Event log (what the coordinator saw, with timestamps): $work\events.csv"
Get-Content "$work\events.csv"
exit $rc
