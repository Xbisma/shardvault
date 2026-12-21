# ShardVault experiment results

Values are the mean, with the minimum to the maximum run in brackets. Machine: see `env.txt`.

```
date        : 2026-12-21 07:23
mode        : full, 5 run(s) per configuration
cpu         : 11th Gen Intel(R) Core(TM) i5-1145G7 @ 2.60GHz
cores       : 4 physical, 8 logical
ram         : 15.7 GB
os          : Microsoft Windows 11 Pro 10.0.26300
power       : on AC power; Balanced
compiler    : g++.exe (Rev7, Built by MSYS2 project) 16.2.0
mpi         : Microsoft MPI Startup Program [Version 10.1.12498.52]
commit      : 5755b19
all MPI ranks run on this one machine; 1 MB chunks; data folders under C:\Users\lenovo\AppData\Local\Temp
```

## E1: blackout (256 MB, zones B and C off for 60 s, lead time 30 s; 5 run(s) OFF, 5 run(s) ON)

| metric | pre-copy OFF | pre-copy ON |
|---|---|---|
| at-risk chunk-seconds (< 2 powered copies) | 912.5 (840.7 to 1032.5) | 0.0 |
| unavailable chunk-seconds (0 copies) | 0.0 | 0.0 |
| chunk-seconds below 3 copies | 15717.1 (15704.2 to 15728.2) | 15728.1 (15710.2 to 15741.0) |
| probe reads | 106.8 (106.0 to 107.0) | 108.0 |
|   ok | 104.4 (103.0 to 105.0) | 108.0 |
|   with a timeout | 1.2 (1.0 to 2.0) | 0.0 |
|   degraded | 1.2 (1.0 to 2.0) | 0.0 |
|   failed | 0.0 | 0.0 |
| probe latency, average (ms) | 67 (61 to 82) | 44 |
| probe latency, max (ms) | 2073 (2057 to 2098) | 78 (71 to 85) |
| copies made before the cut | 0 | 262 |
| MB copied before the cut | 0.0 | 260.0 |
| seconds from lead start to protected | n/a | 2.38 (2.28 to 2.48) |
| surplus copies trimmed | 262 | 262 |

## E2: OpenMP hashing (256 MB, 5 run(s))

| threads | time (s) | MB/s | speedup | efficiency |
|---|---|---|---|---|
| 1 | 1.059 (1.049 to 1.095) | 242 (234 to 244) | 1.00 | 1.00 |
| 2 | 0.579 (0.530 to 0.675) | 446 (379 to 483) | 1.84 (1.55 to 1.98) | 0.92 (0.78 to 0.99) |
| 4 | 0.328 (0.305 to 0.368) | 784 (696 to 839) | 3.25 (2.85 to 3.59) | 0.81 (0.71 to 0.90) |
| 8 | 0.268 (0.256 to 0.285) | 958 (898 to 1000) | 3.97 (3.68 to 4.23) | 0.50 (0.46 to 0.53) |

## E3: scaling with storage nodes (256 MB)

| series | nodes | copies | upload MB/s | download MB/s |
|---|---|---|---|---|
| one copy | 1 | 1 | 110.7 (99.5 to 115.9) | 372.1 (354.8 to 383.8) |
| one copy | 2 | 1 | 138.7 (84.3 to 167.2) | 325.8 (254.7 to 367.3) |
| one copy | 3 | 1 | 167.2 (147.9 to 177.7) | 339.7 (314.6 to 359.2) |
| one copy | 4 | 1 | 177.3 (166.0 to 183.6) | 306.1 (215.9 to 346.0) |
| one copy | 5 | 1 | 183.0 (151.2 to 194.1) | 337.0 (333.0 to 339.7) |
| one copy | 6 | 1 | 186.3 (179.2 to 190.9) | 322.8 (299.8 to 335.5) |
| min(3, nodes) copies | 1 | 1 | 102.8 (87.3 to 112.8) | 350.1 (311.6 to 378.1) |
| min(3, nodes) copies | 2 | 2 | 80.4 (77.5 to 82.4) | 192.7 (187.2 to 205.2) |
| min(3, nodes) copies | 3 | 3 | 60.2 (50.2 to 64.5) | 166.4 (125.9 to 185.6) |
| min(3, nodes) copies | 4 | 3 | 69.0 (63.7 to 75.8) | 175.0 (157.3 to 187.7) |
| min(3, nodes) copies | 5 | 3 | 66.5 (64.4 to 68.2) | 185.1 (182.4 to 188.5) |
| min(3, nodes) copies | 6 | 3 | 75.0 (68.9 to 77.3) | 177.2 (175.4 to 179.1) |

## E4: replication overhead (256 MB, 6 nodes)

| copies N | upload MB/s | upload s | download MB/s | disk MB |
|---|---|---|---|---|
| 1 | 188.9 (172.2 to 197.0) | 1.36 (1.30 to 1.49) | 330.4 (323.7 to 336.5) | 256 |
| 2 | 105.0 (99.9 to 110.5) | 2.44 (2.32 to 2.56) | 180.0 (174.3 to 185.4) | 512 |
| 3 | 76.0 (74.3 to 76.7) | 3.37 (3.34 to 3.45) | 174.4 (166.8 to 178.4) | 768 |

## E5: crash recovery time (node 3)

| file MB | chunks on node | detection (s) | repair (s) | total (s) | repair MB/s |
|---|---|---|---|---|---|
| 64 | 32 | 2.38 (2.32 to 2.41) | 0.35 (0.33 to 0.38) | 2.74 (2.66 to 2.80) | 91.1 (83.3 to 98.1) |
| 128 | 64 | 2.49 (2.43 to 2.58) | 0.63 (0.58 to 0.67) | 3.12 (3.04 to 3.25) | 101.8 (95.5 to 110.3) |
| 256 | 128 | 2.42 (2.13 to 2.79) | 1.26 (1.23 to 1.32) | 3.68 (3.37 to 4.04) | 101.8 (96.8 to 104.2) |

## Disturbed runs

A run is disturbed when the coordinator paused for more than 5 s (normal: below 0.4 s), because the machine paused a process. Such runs are kept here, repeated, and not used in the tables above.

None: every run had a coordinator pause below 5 s.

