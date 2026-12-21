# Phase 5: runs the experiments E1-E5, writes experiments/<exp>/results.csv, then the plots.
#   .\scripts\experiments.ps1                  all five, 5 runs each (about 40 min)
#   .\scripts\experiments.ps1 -Only E2,E5      a subset
#   .\scripts\experiments.ps1 -Quick           small sizes, 1 run, short cut (smoke check, about 4 min)
#   .\scripts\experiments.ps1 -Runs 3 -Out "$env:TEMP\exp"
# Every MPI configuration runs on a fresh temporary data folder that is deleted afterwards.
# Full console output of every run is kept in <Out>\logs (git-ignored).
# A full run refuses to start on battery power (the CPU is throttled and the numbers are not comparable)
# and with uncommitted changes under core\ (the commit in env.txt would not describe the code that ran).
# Override with -AllowBattery / -AllowDirty; -Quick is never refused.
# Exit code 0 when every sanity check passed, 1 otherwise (the CSVs and plots are still written).
[CmdletBinding()]
param(
  [string[]]$Only = @('E1', 'E2', 'E3', 'E4', 'E5'),
  [int]$Runs = 5,
  [switch]$Quick,
  [switch]$AllowBattery,
  [switch]$AllowDirty,
  [string]$Out = ''
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not $Out) { $Out = Join-Path $root 'experiments' }
$env:Path = "C:\msys64\ucrt64\bin;C:\Program Files\Microsoft MPI\Bin;" + $env:Path
$exe = "$root\build\shardvault.exe"
$bench = "$root\build\sv_bench.exe"
if (-not (Test-Path $exe) -or -not (Test-Path $bench)) { & "$root\scripts\build.ps1"; if ($LASTEXITCODE -ne 0) { exit 1 } }
$Only = @($Only | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim().ToUpper() } | Where-Object { $_ })

# ---- sizes
if ($Quick) {
  $Runs = 1
  $cfg = @{ E1MB = 16; E1Cut = 6; E1Lead = 4; E2MB = 64; E3MB = 16; E4MB = 16; E5MB = @(16, 32) }
} else {
  $cfg = @{ E1MB = 256; E1Cut = 60; E1Lead = 30; E2MB = 256; E3MB = 256; E4MB = 256; E5MB = @(64, 128, 256) }
}
$threads = @(1, 2, 4, 8)

New-Item -ItemType Directory -Force $Out, "$Out\logs" | Out-Null
$inv = [Globalization.CultureInfo]::InvariantCulture
$script:fail = 0
function Check([bool]$ok, [string]$what) {
  if ($ok) { Write-Host "    [ ok ] $what" } else { Write-Host "    [FAIL] $what" -ForegroundColor Red; $script:fail++ }
}
function Num($v) { $d = 0.0; [void][double]::TryParse([string]$v, [Globalization.NumberStyles]::Float, $inv, [ref]$d); return $d }

# "RESULT a=1 b=x" -> ordered hashtable (values kept as the invariant strings printed by the C++ code)
function Parse-Kv([string]$line) {
  $h = [ordered]@{}
  foreach ($kv in ($line.Trim() -split '\s+' | Select-Object -Skip 1)) {
    $k, $v = $kv -split '=', 2
    if ($k) { $h[$k] = $v }
  }
  return $h
}

# Runs a native command, logs everything, shows only the result lines; returns the output lines.
function Invoke-Logged([string]$log, [string]$file, [string[]]$argv) {
  "`n>>> $file $($argv -join ' ')" | Add-Content -Encoding utf8 $log
  $ErrorActionPreference = 'Continue'  # a native program's stderr must not stop the script
  $lines = & $file @argv 2>&1 | ForEach-Object { "$_" }
  $rc = $LASTEXITCODE
  $lines | Add-Content -Encoding utf8 $log
  $lines | Where-Object { $_ -like 'RESULT *' -or $_ -clike '*FAIL*' } | ForEach-Object { Write-Host "    $_" }
  return [pscustomobject]@{ Rc = $rc; Lines = @($lines) }
}

function Invoke-Cluster([string]$log, [int]$n, [string[]]$argv) {
  $dir = Join-Path $env:TEMP ("sv_exp_" + [guid]::NewGuid().ToString('N').Substring(0, 8))
  try {
    return Invoke-Logged $log 'mpiexec' (@('-n', "$n", $exe, '--data-dir', $dir) + $argv)
  } finally {
    Remove-Item -Recurse -Force $dir -ErrorAction SilentlyContinue
  }
}

function Add-Row([string]$csv, $row) {
  [pscustomobject]$row | Export-Csv -Append -NoTypeInformation -Encoding utf8 -Path $csv
}

function Start-Exp([string]$name, [string]$title) {
  $d = Join-Path $Out $name.ToLower()
  New-Item -ItemType Directory -Force $d | Out-Null
  Get-ChildItem $d -File -ErrorAction SilentlyContinue | Remove-Item -Force
  Write-Host "`n===== $name : $title =====" -ForegroundColor Cyan
  return $d
}

# ---- environment (for the report: one machine, its exact state)
$cpu = Get-CimInstance Win32_Processor | Select-Object -First 1
$os = Get-CimInstance Win32_OperatingSystem
$bat = Get-CimInstance Win32_Battery -ErrorAction SilentlyContinue | Select-Object -First 1
# BatteryStatus: 1 discharging, 4 low, 5 critical = on battery; 2, 3, 6-9, 11 = on AC (charging or full)
$onBattery = [bool]($bat -and $bat.BatteryStatus -in 1, 4, 5)
if ($onBattery -and -not $Quick -and -not $AllowBattery) {
  Write-Host "REFUSED: the laptop is on battery. Plug it in (or pass -AllowBattery for a throw-away run)." -ForegroundColor Red
  exit 2
}
if ($onBattery) { Write-Host "WARNING: on battery; these numbers are not for the report." -ForegroundColor Yellow }
$gpp = (& g++ --version | Select-Object -First 1)
$mpiv = (& mpiexec -? 2>$null | Select-String 'Version' | Select-Object -First 1)
Push-Location $root
$commit = (& git rev-parse --short HEAD 2>$null)
$dirtyCore = @(& git status --porcelain -- core 2>$null)
$dirty = if (& git status --porcelain 2>$null) { ' (with uncommitted changes)' } else { '' }
Pop-Location
if ($dirtyCore.Count -gt 0 -and -not $Quick -and -not $AllowDirty) {
  Write-Host "REFUSED: uncommitted changes under core\ (commit them first, or pass -AllowDirty):" -ForegroundColor Red
  $dirtyCore | ForEach-Object { Write-Host "  $_" }
  exit 2
}
@(
  "date        : $(Get-Date -Format 'yyyy-MM-dd HH:mm')"
  "mode        : $(if ($Quick) { 'QUICK (smoke sizes, not for the report)' } else { 'full' }), $Runs run(s) per configuration"
  "cpu         : $($cpu.Name.Trim())"
  "cores       : $($cpu.NumberOfCores) physical, $($cpu.NumberOfLogicalProcessors) logical"
  "ram         : $([math]::Round($os.TotalVisibleMemorySize / 1MB, 1)) GB"
  "os          : $($os.Caption) $($os.Version)"
  "power       : $(if ($bat) { if ($onBattery) { 'on battery' } else { 'on AC power' } } else { 'desktop (no battery)' }); $((powercfg /getactivescheme) -replace '.*\((.*)\).*', '$1')"
  "compiler    : $gpp"
  "mpi         : $(if ($mpiv) { $mpiv.Line.Trim() } else { 'MS-MPI' })"
  "commit      : $commit$dirty"
  "all MPI ranks run on this one machine; 1 MB chunks; data folders under $env:TEMP"
) | Set-Content -Encoding utf8 "$Out\env.txt"
Get-Content "$Out\env.txt" | ForEach-Object { Write-Host "  $_" }

$t0 = Get-Date

# ================================================================ E2: OpenMP hashing (no MPI)
if ($Only -contains 'E2') {
  $d = Start-Exp 'E2' "OpenMP SHA-256 hashing, $($cfg.E2MB) MB, threads $($threads -join '/')"
  $log = "$Out\logs\e2.log"; Remove-Item $log -ErrorAction SilentlyContinue
  for ($run = 1; $run -le $Runs; $run++) {
    foreach ($p in $threads) {
      $r = Invoke-Logged $log $bench @('hash', "$($cfg.E2MB)", "$p", '1')
      $line = $r.Lines | Where-Object { $_ -like 'RESULT *' } | Select-Object -Last 1
      Check ($r.Rc -eq 0 -and $line) "run $run, $p thread(s): parallel digests equal the sequential ones"
      if ($line) { $h = Parse-Kv $line; Add-Row "$d\results.csv" ([ordered]@{ run = $run; threads = $h.threads; mb = $h.mb; seconds = $h.min_s; mbps = $h.mbps }) }
    }
  }
}

# ================================================================ disturbed runs
# The machine sometimes pauses a whole process for seconds to minutes (seen: 11 s, 126 s, 283 s). The coordinator
# measures the longest gap between two looks at its messages (max_poll_gap_s, normally below 0.4 s). A run with a gap
# above $MaxGap s is "disturbed": it is written to <exp>\disturbed.csv (never dropped silently) and done again, up
# to 3 attempts. A run that fails with a normal gap is a REAL failure: no retry, a failed check, no CSV row.
$MaxGap = if ($env:SV_MAXGAP) { [double]$env:SV_MAXGAP } else { 5.0 }   # SV_MAXGAP only exists to test this logic
$script:disturbedCount = 0
function Test-Disturbed($h) { return (Num $h.max_poll_gap_s) -gt $MaxGap }
function Add-Disturbed([string]$dir, [string]$what, $h) {
  Add-Row "$dir\disturbed.csv" ([ordered]@{ what = $what; max_poll_gap_s = $h.max_poll_gap_s; ok = $h.ok })
  $script:disturbedCount++
  Write-Host "    DISTURBED: $what paused $($h.max_poll_gap_s) s; kept in disturbed.csv, repeating" -ForegroundColor Yellow
}

# bench with $Runs clean runs: repeats the missing ones when some were disturbed. Returns the accepted rows.
function Invoke-BenchSeries([string]$d, [string]$log, [int]$ranks, [int]$replicas, [int]$mb, [string]$label) {
  $have = @()
  for ($attempt = 1; $attempt -le 3 -and $have.Count -lt $Runs; $attempt++) {
    $need = $Runs - $have.Count
    $r = Invoke-Cluster $log $ranks @('--replicas', "$replicas", 'bench', "$mb", "$need")
    $res = @($r.Lines | Where-Object { $_ -like 'RESULT *' })
    if ($res.Count -ne $need) { Check $false "${label}: $($res.Count) of $need runs finished"; }
    foreach ($line in $res) {
      $h = Parse-Kv $line
      if (Test-Disturbed $h) { Add-Disturbed $d "$label run $($h.run)" $h; continue }
      if ($h.ok -ne '1') { Check $false "${label}: a run failed (upload or download wrong); not written to the CSV"; continue }
      $h['run'] = "$($have.Count + 1)"
      $have += , $h
    }
  }
  Check ($have.Count -eq $Runs) "${label}: $($have.Count) of $Runs clean runs"
  return $have
}

# ================================================================ E3: scaling with storage nodes
if ($Only -contains 'E3') {
  $d = Start-Exp 'E3' "throughput with 1-6 storage nodes, $($cfg.E3MB) MB, $Runs run(s)"
  $log = "$Out\logs\e3.log"; Remove-Item $log -ErrorAction SilentlyContinue
  foreach ($series in @(@{ name = 'one copy'; rep = 1 }, @{ name = 'min(3, nodes) copies'; rep = 3 })) {
    for ($k = 2; $k -le 7; $k++) {
      Write-Host "  $($k - 1) node(s), $($series.name)"
      $rows = Invoke-BenchSeries $d $log $k $series.rep $cfg.E3MB "$($k - 1) node(s), $($series.name)"
      foreach ($h in $rows) {
        Add-Row "$d\results.csv" ([ordered]@{ series = $series.name; run = $h.run; nodes = $h.nodes; replicas = $h.replicas; mb = $h.mb
            put_s = $h.put_s; put_mbps = $h.put_mbps; get_s = $h.get_s; get_mbps = $h.get_mbps; hash_s = $h.hash_s
            disk_mb = $h.disk_mb; max_poll_gap_s = $h.max_poll_gap_s })
      }
    }
  }
}

# ================================================================ E4: replication overhead
if ($Only -contains 'E4') {
  $d = Start-Exp 'E4' "replication factor 1/2/3, 6 nodes, $($cfg.E4MB) MB, $Runs run(s)"
  $log = "$Out\logs\e4.log"; Remove-Item $log -ErrorAction SilentlyContinue
  foreach ($n in 1, 2, 3) {
    Write-Host "  $n cop$(if ($n -eq 1) { 'y' } else { 'ies' }) per chunk"
    $rows = Invoke-BenchSeries $d $log 7 $n $cfg.E4MB "N=$n"
    $expect = $n * $cfg.E4MB
    foreach ($h in $rows) {
      Check ([math]::Abs((Num $h.disk_mb) - $expect) -le 0.05 * $expect) "N=$n run $($h.run): disk $($h.disk_mb) MB is about $n x $($cfg.E4MB) MB"
      Add-Row "$d\results.csv" ([ordered]@{ replicas = $n; run = $h.run; mb = $h.mb; put_s = $h.put_s; put_mbps = $h.put_mbps
          get_s = $h.get_s; get_mbps = $h.get_mbps; disk_mb = $h.disk_mb; max_poll_gap_s = $h.max_poll_gap_s })
    }
  }
}

# ================================================================ E5: crash recovery time
if ($Only -contains 'E5') {
  $d = Start-Exp 'E5' "crash recovery of node 3, $($cfg.E5MB -join '/') MB, $Runs run(s)"
  $log = "$Out\logs\e5.log"; Remove-Item $log -ErrorAction SilentlyContinue
  foreach ($m in $cfg.E5MB) {
    for ($run = 1; $run -le $Runs; $run++) {
      Write-Host "  $m MB, run $run"
      $h = $null
      for ($attempt = 1; $attempt -le 3 -and -not $h; $attempt++) {
        $r = Invoke-Cluster $log 7 @('recoverytest', "$m", '3')
        $line = $r.Lines | Where-Object { $_ -like 'RESULT *' } | Select-Object -Last 1
        if (-not $line) { Check $false "$m MB run ${run}: no result (the test did not finish)"; break }
        $hh = Parse-Kv $line
        if (Test-Disturbed $hh) { Add-Disturbed $d "$m MB run $run" $hh; continue }
        Check ($r.Rc -eq 0) "$m MB run ${run}: detected, repaired, data intact"
        $h = $hh
      }
      if (-not $h) { continue }
      $det = Num $h.detect_s
      Check ($det -ge 2.0 -and $det -le 4.5) "detection after $det s (expected 2 to 4.5 s)"
      Add-Row "$d\results.csv" ([ordered]@{ mb = $m; run = $run; chunks_on_node = $h.chunks_on_node; mb_on_node = $h.mb_on_node
          detect_s = $h.detect_s; repair_s = $h.repair_s; total_s = $h.total_s; copies_made = $h.copies_made
          repairs_failed = $h.repairs_failed; repair_mbps = $h.repair_mbps; max_poll_gap_s = $h.max_poll_gap_s })
    }
  }
}

# ================================================================ E1: blackout, pre-copy off vs on (longest, last)
if ($Only -contains 'E1') {
  $d = Start-Exp 'E1' "blackout of zones B and C: $($cfg.E1MB) MB, $($cfg.E1Cut) s cut, $($cfg.E1Lead) s lead, $Runs run(s) per mode"
  $log = "$Out\logs\e1.log"; Remove-Item $log -ErrorAction SilentlyContinue
  for ($run = 1; $run -le $Runs; $run++) {
    $pair = @{}
    foreach ($mode in 'off', 'on') {
      Write-Host "  run $run, pre-copy $($mode.ToUpper())"
      $h = $null; $ok = $null
      for ($attempt = 1; $attempt -le 3 -and -not $h; $attempt++) {
        $r = Invoke-Cluster $log 7 @('cuttest', $mode, "$($cfg.E1MB)", "$($cfg.E1Cut)", "$($cfg.E1Lead)")
        $line = $r.Lines | Where-Object { $_ -like 'RESULT *' } | Select-Object -Last 1
        if (-not $line) { Check $false "run $run $($mode): the test did not finish"; break }
        $hh = Parse-Kv $line
        if (Test-Disturbed $hh) { Add-Disturbed $d "run $run $mode" $hh; continue }
        Check ($r.Rc -eq 0) "run $run $($mode): schedule executed, data intact, back to 3 copies"
        $h = $hh; $ok = $r
      }
      if (-not $h) { continue }
      $pair[$mode] = $h
      $row = [ordered]@{ run = $run }
      foreach ($k in $h.Keys) { $row[$k] = $h[$k] }
      Add-Row "$d\results.csv" $row
      foreach ($s in ($ok.Lines | Where-Object { $_ -like 'SAMPLE *' })) {
        $p = Parse-Kv $s
        Add-Row "$d\timeline.csv" ([ordered]@{ run = $run; mode = $mode; t = $p.t; c0 = $p.c0; c1 = $p.c1; c2 = $p.c2; c3 = $p.c3 })
      }
    }
    if ($pair.on) {
      Check ((Num $pair.on.at_risk_chunk_s) -le 1.0) "run $run ON: at-risk chunk-seconds close to 0 ($($pair.on.at_risk_chunk_s))"
      Check ((Num $pair.on.unprotected_at_cut) -eq 0) "run $run ON: every chunk protected before the cut"
    }
    if ($pair.on -and $pair.off) {
      Check ((Num $pair.on.at_risk_chunk_s) -lt (Num $pair.off.at_risk_chunk_s)) "run ${run}: ON has fewer at-risk chunk-seconds than OFF"
    }
  }
}
if ($script:disturbedCount -gt 0) {
  Write-Host "`n$($script:disturbedCount) disturbed run(s) were repeated (see <exp>\disturbed.csv); they are listed in summary.md." -ForegroundColor Yellow
}

# ================================================================ plots
Write-Host "`n===== plots =====" -ForegroundColor Cyan
$py = "$root\experiments\.venv\Scripts\python.exe"
if (Test-Path $py) {
  $ErrorActionPreference = 'Continue'
  & $py "$root\experiments\plot.py" $Out 2>&1 | ForEach-Object { "  $_" }
  $ErrorActionPreference = 'Stop'
  Check ($LASTEXITCODE -eq 0) "plots and summary.md written"
} else {
  Write-Host "  experiments\.venv is missing; create it once (docs/setup.md):" -ForegroundColor Yellow
  Write-Host "    py -3 -m venv experiments\.venv; experiments\.venv\Scripts\python -m pip install -r experiments\requirements.txt"
  $script:fail++
}

$mins = [math]::Round(((Get-Date) - $t0).TotalMinutes, 1)
if ($script:fail -eq 0) { Write-Host "`nEXPERIMENTS PASSED ($mins min) -> $Out" -ForegroundColor Green; exit 0 }
Write-Host "`nEXPERIMENTS: $script:fail check(s) FAILED ($mins min) -> $Out" -ForegroundColor Red
exit 1
