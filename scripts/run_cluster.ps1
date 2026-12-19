# Start the ShardVault cluster: 1 coordinator + 6 storage nodes.
param([int]$Processes = 7)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$env:Path = "C:\msys64\ucrt64\bin;C:\Program Files\Microsoft MPI\Bin;" + $env:Path

mpiexec -n $Processes "$root\build\shardvault.exe"
exit $LASTEXITCODE
