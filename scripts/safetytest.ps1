# Data-safety test: metadata damage, overwrites, damaged copies, fewer nodes, write quorum, stray files.
# Black-box: it runs the real program (7 MPI ranks) and then looks at the files on disk. About 80 s.
#   .\scripts\safetytest.ps1            all six parts
#   .\scripts\safetytest.ps1 -Only 3    one part
[CmdletBinding()]
param([int]$Only = 0)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$env:Path = "C:\msys64\ucrt64\bin;C:\Program Files\Microsoft MPI\Bin;" + $env:Path
$exe = "$root\build\shardvault.exe"
if (-not (Test-Path $exe)) { & "$root\scripts\build.ps1"; if ($LASTEXITCODE -ne 0) { exit 1 } }

$work = Join-Path $env:TEMP "shardvault_safetytest_$PID"
New-Item -ItemType Directory $work | Out-Null
$fail = 0

function Check([bool]$ok, [string]$what) {
  if ($ok) { Write-Host "  [ ok ] $what" } else { Write-Host "  [FAIL] $what" -ForegroundColor Red; $script:fail++ }
}
function New-RandomFile([string]$name, [int]$seed, [int]$bytes) {
  $b = New-Object byte[] $bytes
  (New-Object Random $seed).NextBytes($b)
  $p = Join-Path $work $name
  [IO.File]::WriteAllBytes($p, $b)
  return $p
}
# Runs shell commands in one session of the program. Returns its exit code and its output.
function Invoke-Vault([string]$data, [string[]]$commands, [int]$ranks = 7) {
  $script = Join-Path $work 'commands.txt'
  $commands | Set-Content -Encoding ascii $script
  $text = & mpiexec -n $ranks $exe --data-dir $data --script $script
  return [pscustomobject]@{ Rc = $LASTEXITCODE; Text = ($text -join "`n") }
}
function Get-Copies([string]$data) { return @(Get-ChildItem -Path "$data\node_*\*.chunk" -ErrorAction SilentlyContinue) }
# A chunk file is good when the SHA-256 of its bytes is its name.
function Test-Copy($file) { return (Get-FileHash $file.FullName).Hash -eq $file.BaseName }
function Test-Same([string]$a, [string]$b) { return (Test-Path $b) -and (Get-FileHash $a).Hash -eq (Get-FileHash $b).Hash }

$f1 = New-RandomFile 'f1.bin' 1 (4 * 1MB)
$f2 = New-RandomFile 'f2.bin' 2 (4 * 1MB)
$one = New-RandomFile 'one.bin' 3 1000
$out = Join-Path $work 'out.bin'

if ($Only -in 0, 1) {
  Write-Host "1. damaged metadata"
  $d = Join-Path $work 'd1'
  $null = Invoke-Vault $d @("put `"$f1`" a.bin")
  $good = [IO.File]::ReadAllText("$d\metadata.json")
  [IO.File]::WriteAllText("$d\metadata.json", $good.Substring(0, 200))
  $r = Invoke-Vault $d @("get a.bin `"$out`"")
  Check ($r.Rc -eq 0 -and (Test-Same $f1 $out)) "a damaged metadata.json is recovered and the file still downloads"
  Get-ChildItem $d -File -Filter 'metadata.json*' | ForEach-Object { [IO.File]::WriteAllText($_.FullName, 'broken') }
  $r = Invoke-Vault $d @("put `"$f2`" b.bin")
  Check ($r.Rc -ne 0) "with no readable metadata the program refuses to start"
  Check ((Get-Copies $d).Count -eq 12) "and every stored chunk is still on disk"
  Get-ChildItem $d -File -Filter 'metadata.json*' | Remove-Item
  $r = Invoke-Vault $d @("ls")
  Check ($r.Rc -ne 0 -and (Get-Copies $d).Count -eq 12) "the same when the metadata is missing but the nodes hold chunks"
}

if ($Only -in 0, 2) {
  Write-Host "2. uploading a new version"
  $d = Join-Path $work 'd2'
  $r = Invoke-Vault $d @("put `"$f1`" a.bin", "put `"$f2`" a.bin", "wait 1", "get a.bin `"$out`"")
  Check ((Test-Same $f2 $out) -and (Get-Copies $d).Count -eq 12) "the old version's chunks are deleted from the disks"
  $r = Invoke-Vault $d @("put `"$f2`" b.bin", "put `"$f2`" a.bin", "put `"$f1`" a.bin", "wait 1", "get b.bin `"$out`"")
  Check ((Test-Same $f2 $out) -and (Get-Copies $d).Count -eq 24) "chunks that a file still uses are kept"
}

if ($Only -in 0, 3) {
  Write-Host "3. damaged copies"
  $d = Join-Path $work 'd3'
  $null = Invoke-Vault $d @("put `"$f1`" a.bin")
  $i = 0
  foreach ($g in (Get-Copies $d | Group-Object Name)) { [IO.File]::WriteAllText($g.Group[$i++ % 3].FullName, 'bad') }
  $r = Invoke-Vault $d @("get a.bin `"$out`"", "get a.bin `"$out`"", "wait 3")
  $copies = Get-Copies $d
  Check ((Test-Same $f1 $out) -and $copies.Count -eq 12 -and @($copies | Where-Object { -not (Test-Copy $_) }).Count -eq 0) `
    "after two downloads every damaged copy has been replaced by a good one"
  $d = Join-Path $work 'd3b'
  $null = Invoke-Vault $d @("put `"$one`" one.bin")
  $held = @(Get-Copies $d | Sort-Object FullName)
  [IO.File]::WriteAllText($held[1].FullName, 'bad')              # the copy the repair reads first
  $dead = $held[2].Directory.Name                                # and another holder dies
  $r = Invoke-Vault $d @("crash $($dead -replace 'node_', '')", "wait 7")
  $alive = @(Get-Copies $d | Where-Object { $_.Directory.Name -ne $dead })
  Check (@($alive | Where-Object { Test-Copy $_ }).Count -eq 3) "a repair does not give up when the copy it reads from is damaged"
}

if ($Only -in 0, 4) {
  Write-Host "4. fewer nodes than before"
  $d = Join-Path $work 'd4'
  $null = Invoke-Vault $d @("put `"$f1`" a.bin")
  $r = Invoke-Vault $d @("wait 1", "get a.bin `"$out`"") 4
  Check ($r.Rc -eq 0 -and (Test-Same $f1 $out)) "a folder written by 6 storage nodes opens with 3"
  Remove-Item $out
  $r = Invoke-Vault $d @("get a.bin `"$out`"")
  Check ($r.Rc -eq 0 -and (Test-Same $f1 $out)) "and again with all 6"
}

if ($Only -in 0, 5) {
  Write-Host "5. write quorum"
  $d = Join-Path $work 'd5'
  $r = Invoke-Vault $d @('crash 2', 'crash 3', 'crash 4', 'crash 5', 'crash 6', 'wait 5', "put `"$f1`" a.bin", 'wait 1')
  Check ($r.Rc -ne 0 -and (Get-Copies $d).Count -eq 0) "an upload is refused when only 1 of 6 nodes is alive"
  $d = Join-Path $work 'd5b'
  $r = Invoke-Vault $d @("put `"$f1`" a.bin") 2
  Check ($r.Rc -eq 0) "a cluster that has only 1 storage node still accepts uploads"
  $d = Join-Path $work 'd5c'
  $r = Invoke-Vault $d @('crash 2', 'wait 5', 'lead 60', 'cut B in 50 for 5', 'cut C in 50 for 5', 'wait 1', "put `"$f1`" a.bin")
  $few = @(Get-Copies $d | Group-Object Name | Where-Object { $_.Count -lt 2 })
  Check ($r.Rc -eq 0 -and (Get-Copies $d).Count -ge 8 -and $few.Count -eq 0) "shortly before a power cut nodes that are about to go off help to reach 2 copies"
}

if ($Only -in 0, 6) {
  Write-Host "6. deleting while a node is down"
  $d = Join-Path $work 'd6'
  $r = Invoke-Vault $d @("put `"$f1`" a.bin", "put `"$f2`" keep.bin", 'crash 1', 'crash 3', 'wait 5', 'rm a.bin',
    'restore 1', 'restore 3', 'wait 13', "get keep.bin `"$out`"")
  Check ((Get-Copies $d).Count -eq 12) "chunks of the deleted file disappear when the nodes come back"
  Check (Test-Same $f2 $out) "the other file is untouched"
  $r = Invoke-Vault $d @('crash 1', 'rm keep.bin', 'restore 1', 'wait 1')
  Check ((Get-Copies $d).Count -eq 0) "also when the crash was not noticed yet"
  $r = Invoke-Vault $d @("put `"$f1`" a.bin", 'crash 3', 'rm a.bin')
  $r = Invoke-Vault $d @('wait 1')
  Check ((Get-Copies $d).Count -eq 0) "also when the node comes back after a restart"
}

Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
if ($fail -eq 0) { Write-Host "SAFETYTEST PASSED" -ForegroundColor Green; exit 0 }
Write-Host "SAFETYTEST FAILED ($fail check(s))" -ForegroundColor Red
exit 1
