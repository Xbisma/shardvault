# Start the ShardVault cluster: 1 coordinator + 6 storage nodes.
# Extra arguments go to the program, e.g.:
#   .\scripts\run_cluster.ps1 selftest 64
#   .\scripts\run_cluster.ps1 put C:\files\report.pdf
#   .\scripts\run_cluster.ps1            (interactive shell)
# Use -Processes N (2..7) to run with fewer storage nodes (name it explicitly: -Processes 4).
[CmdletBinding(PositionalBinding = $false)]
param(
  [int]$Processes = 7,
  [Parameter(ValueFromRemainingArguments = $true)] [string[]]$ProgramArgs
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$env:Path = "C:\msys64\ucrt64\bin;C:\Program Files\Microsoft MPI\Bin;" + $env:Path
Set-Location $root   # the default data directory is <repo>\data

mpiexec -n $Processes "$root\build\shardvault.exe" @ProgramArgs
exit $LASTEXITCODE
