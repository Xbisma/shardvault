# Experiment E1 building block: the same blackout (zones B and C lose power for 10 s) with the
# pre-copy feature OFF (Phase 2 behaviour: repair after the cut) and ON (copy before the cut),
# each on a fresh data folder, measured the same way, then compared. Takes about 2 x 45 s.
#   .\scripts\cuttest.ps1            (48 MB file, the default)
#   .\scripts\cuttest.ps1 -MB 96
[CmdletBinding()]
param([int]$MB = 48)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$env:Path = "C:\msys64\ucrt64\bin;C:\Program Files\Microsoft MPI\Bin;" + $env:Path
$exe = "$root\build\shardvault.exe"
if (-not (Test-Path $exe)) { & "$root\scripts\build.ps1"; if ($LASTEXITCODE -ne 0) { exit 1 } }

function Invoke-CutRun([string]$mode) {
  $dir = Join-Path $env:TEMP "shardvault_cuttest_$mode"
  if (Test-Path $dir) { Remove-Item -Recurse -Force $dir }
  Write-Host "`n===== pre-copy $($mode.ToUpper()) =====" -ForegroundColor Cyan
  mpiexec -n 7 $exe --data-dir $dir cuttest $mode $MB | Tee-Object -Variable lines | Out-Host
  $rc = $LASTEXITCODE
  Remove-Item -Recurse -Force $dir -ErrorAction SilentlyContinue
  $result = @{}
  $line = $lines | Where-Object { $_ -like 'RESULT *' } | Select-Object -Last 1
  if ($line) {
    foreach ($kv in ($line -split ' ' | Select-Object -Skip 1)) {
      $k, $v = $kv -split '=', 2
      $d = 0.0
      if ([double]::TryParse($v, [Globalization.NumberStyles]::Float, [Globalization.CultureInfo]::InvariantCulture, [ref]$d)) { $result[$k] = $d } else { $result[$k] = $v }
    }
  }
  return [pscustomobject]@{ Rc = $rc; R = $result }
}

$off = Invoke-CutRun 'off'
$on = Invoke-CutRun 'on'

$fail = 0
function Check([bool]$ok, [string]$what) {
  if ($ok) { Write-Host "  [ ok ] $what" } else { Write-Host "  [FAIL] $what" -ForegroundColor Red; $script:fail++ }
}

Write-Host "`n===== comparison =====" -ForegroundColor Cyan
Check ($off.Rc -eq 0 -and $on.Rc -eq 0) "both runs passed their own checks (schedule executed, data intact, back to 3 copies)"
if ($off.R.Count -eq 0 -or $on.R.Count -eq 0) {
  Write-Host "  [FAIL] no RESULT line found" -ForegroundColor Red
  exit 1
}
$o = $off.R; $n = $on.R

Write-Host ""
Write-Host ("{0,-34} {1,12} {2,12}" -f 'metric (physical state of nodes)', 'pre-copy OFF', 'pre-copy ON')
$rows = @(
  @('at-risk chunk-seconds (< 2 copies)', 'at_risk_chunk_s', 1),
  @('unavailable chunk-seconds (0 copies)', 'unavail_chunk_s', 1),
  @('probe reads', 'probes', 0),
  @('  ok', 'probes_ok', 0),
  @('  with timeouts', 'probe_timeouts', 0),
  @('  degraded (single copy)', 'probe_degraded', 0),
  @('  failed', 'probe_failed', 0),
  @('probe latency, max (ms)', 'lat_max_ms', 0),
  @('probe latency, average (ms)', 'lat_avg_ms', 0),
  @('copies made before the cut', 'precopy_copies', 0),
  @('MB copied before the cut', 'precopy_mb', 1),
  @('surplus copies trimmed after', 'trimmed', 0)
)
foreach ($r in $rows) {
  Write-Host ("{0,-34} {1,12} {2,12}" -f $r[0], $o[$r[1]].ToString("F$($r[2])"), $n[$r[1]].ToString("F$($r[2])"))
}
Write-Host ""

Write-Host "feature ON:"
Check ($n['at_risk_chunk_s'] -le 1.0) "at-risk chunk-seconds close to 0 ($($n['at_risk_chunk_s']))"
Check ($n['probe_failed'] -eq 0) "no failed reads"
Check ($n['probe_timeouts'] -eq 0) "no probe timeouts"
Check ($n['probe_degraded'] -eq 0) "no degraded reads"
Check ($n['unprotected_at_cut'] -eq 0) "every chunk was protected when the power was cut"

Write-Host "feature OFF (Phase 2 behaviour):"
# The coordinator notices the cut 2 to 3 s after it (heartbeat silence) and repairs within about 0.5 s,
# so every chunk is at risk for at least ~2 s. (The plan said 3 s; the detection time is 3 s after the
# LAST heartbeat, which was up to 1 s before the cut.)
Check ($o['at_risk_chunk_s'] -ge 2.0 * $o['chunks']) "at-risk chunk-seconds clearly greater: $($o['at_risk_chunk_s']) >= 2 s x $($o['chunks']) chunks"
Check (($o['probe_timeouts'] + $o['probe_degraded']) -ge 1) "timeouts or degraded reads appear"

Write-Host "ON is better than OFF:"
Check ($n['at_risk_chunk_s'] -lt $o['at_risk_chunk_s']) "fewer at-risk chunk-seconds"
Check (($n['probe_timeouts'] + $n['probe_degraded'] + $n['probe_failed']) -lt ($o['probe_timeouts'] + $o['probe_degraded'] + $o['probe_failed'])) "fewer timeouts, degraded and failed reads"
Check ($n['lat_max_ms'] -lt $o['lat_max_ms']) "lower worst-case read latency"

if ($fail -eq 0) { Write-Host "`nCUTTEST COMPARISON PASSED" -ForegroundColor Green; exit 0 }
Write-Host "`nCUTTEST COMPARISON FAILED ($fail check(s))" -ForegroundColor Red
exit 1
