# ShardVault experiment results

Values are the mean, with the minimum to the maximum run in brackets. Machine: see `env.txt`.

```
date        : 2026-12-20 18:36
mode        : full, 5 run(s) per configuration
cpu         : 11th Gen Intel(R) Core(TM) i5-1145G7 @ 2.60GHz
cores       : 4 physical, 8 logical
ram         : 15.7 GB
os          : Microsoft Windows 11 Pro 10.0.26300
power       : on AC power; Balanced
compiler    : g++.exe (Rev7, Built by MSYS2 project) 16.2.0
mpi         : Microsoft MPI Startup Program [Version 10.1.12498.52]
commit      : 0bd420e
all MPI ranks run on this one machine; 1 MB chunks; data folders under C:\Users\lenovo\AppData\Local\Temp
```

## E1: blackout (256 MB, zones B and C off for 60 s, lead time 30 s; 5 run(s) OFF, 5 run(s) ON)

| metric | pre-copy OFF | pre-copy ON |
|---|---|---|
| at-risk chunk-seconds (< 2 powered copies) | 996.8 (844.9 to 1212.3) | 0.0 |
| unavailable chunk-seconds (0 copies) | 0.0 | 0.0 |
| chunk-seconds below 3 copies | 34471.4 (15710.6 to 78941.0) | 15717.8 (15710.0 to 15724.5) |
| probe reads | 93.4 (57.0 to 107.0) | 108.0 |
|   ok | 91.0 (54.0 to 105.0) | 108.0 |
|   with a timeout | 1.2 (1.0 to 2.0) | 0.0 |
|   degraded | 1.2 (0.0 to 2.0) | 0.0 |
|   failed | 0.0 | 0.0 |
| probe latency, average (ms) | 72 (63 to 83) | 45 (43 to 48) |
| probe latency, max (ms) | 2101 (2053 to 2231) | 66 (53 to 91) |
| copies made before the cut | 0 | 262 |
| MB copied before the cut | 0.0 | 260.0 |
| seconds from lead start to protected | n/a | 2.46 (2.40 to 2.51) |
| surplus copies trimmed | 262 | 262 |

## E2: OpenMP hashing (256 MB, 5 run(s))

| threads | time (s) | MB/s | speedup | efficiency |
|---|---|---|---|---|
| 1 | 1.083 (1.048 to 1.126) | 237 (227 to 244) | 1.00 | 1.00 |
| 2 | 0.567 (0.543 to 0.644) | 454 (398 to 472) | 1.92 (1.63 to 2.07) | 0.96 (0.82 to 1.03) |
| 4 | 0.316 (0.302 to 0.348) | 812 (736 to 848) | 3.43 (3.24 to 3.54) | 0.86 (0.81 to 0.88) |
| 8 | 0.262 (0.255 to 0.276) | 979 (928 to 1004) | 4.14 (4.05 to 4.28) | 0.52 (0.51 to 0.54) |

## E3: scaling with storage nodes (256 MB)

| series | nodes | copies | upload MB/s | download MB/s |
|---|---|---|---|---|
| one copy | 1 | 1 | 116.6 (115.4 to 118.3) | 383.7 (376.7 to 396.1) |
| one copy | 2 | 1 | 162.0 (145.4 to 173.9) | 374.9 (349.8 to 407.1) |
| one copy | 3 | 1 | 177.3 (169.5 to 179.9) | 342.7 (334.8 to 350.2) |
| one copy | 4 | 1 | 189.2 (178.6 to 193.1) | 336.8 (316.2 to 344.7) |
| one copy | 5 | 1 | 190.0 (178.4 to 193.9) | 334.7 (326.6 to 341.1) |
| one copy | 6 | 1 | 191.4 (185.1 to 197.7) | 326.6 (298.2 to 344.1) |
| min(3, nodes) copies | 1 | 1 | 111.1 (107.5 to 113.0) | 365.1 (355.7 to 374.6) |
| min(3, nodes) copies | 2 | 2 | 85.6 (83.7 to 87.9) | 201.2 (197.8 to 205.0) |
| min(3, nodes) copies | 3 | 3 | 71.2 (70.7 to 71.7) | 193.0 (189.2 to 197.4) |
| min(3, nodes) copies | 4 | 3 | 73.8 (70.0 to 75.3) | 182.1 (160.3 to 188.8) |
| min(3, nodes) copies | 5 | 3 | 65.2 (63.8 to 67.8) | 183.0 (171.7 to 189.9) |
| min(3, nodes) copies | 6 | 3 | 75.1 (73.9 to 76.0) | 175.2 (166.9 to 181.8) |

## E4: replication overhead (256 MB, 6 nodes)

| copies N | upload MB/s | upload s | download MB/s | disk MB |
|---|---|---|---|---|
| 1 | 187.8 (171.8 to 197.2) | 1.37 (1.30 to 1.49) | 331.3 (314.3 to 339.9) | 256 |
| 2 | 101.6 (89.7 to 107.7) | 2.53 (2.38 to 2.85) | 178.8 (164.8 to 183.8) | 512 |
| 3 | 67.1 (50.5 to 77.2) | 3.91 (3.32 to 5.07) | 158.8 (119.7 to 178.5) | 768 |

## E5: crash recovery time (node 3)

| file MB | chunks on node | detection (s) | repair (s) | total (s) | repair MB/s |
|---|---|---|---|---|---|
| 64 | 32 | 2.56 (2.22 to 2.98) | 0.36 (0.32 to 0.40) | 2.92 (2.54 to 3.37) | 88.2 (80.5 to 101.0) |
| 128 | 64 | 2.44 (2.08 to 3.03) | 0.66 (0.62 to 0.71) | 3.10 (2.73 to 3.65) | 97.6 (89.5 to 103.4) |
| 256 | 128 | 2.70 (2.20 to 2.94) | 1.68 (1.22 to 3.33) | 4.38 (3.47 to 5.94) | 88.5 (38.4 to 105.2) |

