# Watch a load-shedding blackout twice: with the pre-copy feature ON (chunks are copied to zone A
# before zones B and C lose power) and OFF (the coordinator ignores the schedule, Phase 2 behaviour).
# About 45 s per run. Use -Mode on, off or both.
[CmdletBinding()]
param([ValidateSet('on', 'off', 'both')][string]$Mode = 'both')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot

function Invoke-BlackoutDemo([string]$precopy) {
  $work = Join-Path $env:TEMP "shardvault_blackout_$precopy"
  if (Test-Path $work) { Remove-Item -Recurse -Force $work }
  New-Item -ItemType Directory $work | Out-Null

  $src = Join-Path $work 'big.bin'
  $out = Join-Path $work 'big_copy.bin'
  $bytes = New-Object byte[] 20000000
  (New-Object Random 3).NextBytes($bytes)
  [IO.File]::WriteAllBytes($src, $bytes)

  # Timeline after the two `cut` commands (t = 0): copying starts at 6 s, power goes at 12 s,
  # comes back at 24 s, the extra copies are trimmed after a 10 s quiet period (about 35 s).
  $script = Join-Path $work 'demo.txt'
  @"
put "$src" big.bin
precopy $precopy
lead 6
cut B in 12 for 12
cut C in 12 for 12
cuts
# t = 0..8 s: with pre-copy on, nodes 3-6 turn LEAVING at 6 s and chunks are copied into zone A
wait 8
nodes
health
# t = 8..14 s: the power goes at 12 s (with pre-copy off the coordinator does not know yet)
wait 5
nodes
get big.bin "$out"
# a few seconds later: with pre-copy off the silent nodes are declared DEAD and repair starts
wait 3
nodes
health
# t = 24 s: the power is back
wait 11
nodes
# after the quiet period the extra copies are removed
wait 13
nodes
health
"@ | Set-Content -Encoding ascii $script

  Write-Host "`n=================== pre-copy $($precopy.ToUpper()) ===================" -ForegroundColor Cyan
  & "$root\scripts\run_cluster.ps1" --data-dir $work --script $script
  Write-Host ""
  Write-Host "Downloaded copy identical to original: $((Get-FileHash $src).Hash -eq (Get-FileHash $out).Hash)"
  Write-Host "Event log (power_off, node_leaving, protected, node_dead, trim ...): $work\events.csv"
  Get-Content "$work\events.csv" | Where-Object { $_ -notmatch 'repair_(start|done)|,trim,' }
}

if ($Mode -in 'on', 'both') { Invoke-BlackoutDemo 'on' }
if ($Mode -in 'off', 'both') { Invoke-BlackoutDemo 'off' }
