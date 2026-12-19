# Configure and build the C++ core (MS-MPI + MSYS2 g++ + OpenMP).
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$env:Path = "C:\msys64\ucrt64\bin;C:\Program Files\Microsoft MPI\Bin;" + $env:Path

cmake -S "$root\core" -B "$root\build" -G Ninja
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
cmake --build "$root\build"
exit $LASTEXITCODE
