# ShardVault experiment results

Values are the mean, with the minimum to the maximum run in brackets. Machine: see `env.txt`.

```
date        : 2026-12-20 17:07
mode        : full, 5 run(s) per configuration
cpu         : 11th Gen Intel(R) Core(TM) i5-1145G7 @ 2.60GHz
cores       : 4 physical, 8 logical
ram         : 15.7 GB
os          : Microsoft Windows 11 Pro 10.0.26300
power       : on battery; Balanced
compiler    : g++.exe (Rev7, Built by MSYS2 project) 16.2.0
mpi         : Microsoft MPI Startup Program [Version 10.1.12498.52]
commit      : 470122d (with uncommitted changes)
all MPI ranks run on this one machine; 1 MB chunks; data folders under C:\Users\lenovo\AppData\Local\Temp
```

## E1: blackout (256 MB, zones B and C off for 60 s, lead time 30 s; 5 run(s) OFF, 5 run(s) ON)

| metric | pre-copy OFF | pre-copy ON |
|---|---|---|
| at-risk chunk-seconds (< 2 powered copies) | 1385.6 (1097.8 to 1473.8) | 0.0 |
| unavailable chunk-seconds (0 copies) | 0.0 | 0.0 |
| chunk-seconds below 3 copies | 15724.8 (15706.4 to 15735.9) | 15730.1 (15726.8 to 15735.7) |
| probe reads | 105.8 (105.0 to 106.0) | 108.0 |
|   ok | 102.8 (102.0 to 103.0) | 108.0 |
|   with a timeout | 1.2 (1.0 to 2.0) | 0.0 |
|   degraded | 1.8 (1.0 to 2.0) | 0.0 |
|   failed | 0.0 | 0.0 |
| probe latency, average (ms) | 104 (99 to 117) | 80 (78 to 82) |
| probe latency, max (ms) | 2134 (2097 to 2174) | 134 (113 to 159) |
| copies made before the cut | 0 | 262 |
| MB copied before the cut | 0.0 | 260.0 |
| seconds from lead start to protected | n/a | 3.67 (3.63 to 3.73) |
| surplus copies trimmed | 262 | 262 |

## E2: OpenMP hashing (256 MB, 5 run(s))

| threads | time (s) | MB/s | speedup | efficiency |
|---|---|---|---|---|
| 1 | 1.696 (1.510 to 1.808) | 152 (142 to 170) | 1.00 | 1.00 |
| 2 | 1.146 (1.045 to 1.240) | 225 (206 to 245) | 1.49 (1.22 to 1.70) | 0.75 (0.61 to 0.85) |
| 4 | 0.764 (0.670 to 0.820) | 337 (312 to 382) | 2.24 (1.86 to 2.70) | 0.56 (0.46 to 0.67) |
| 8 | 0.595 (0.547 to 0.708) | 434 (362 to 468) | 2.89 (2.13 to 3.28) | 0.36 (0.27 to 0.41) |

## E3: scaling with storage nodes (256 MB)

| series | nodes | copies | upload MB/s | download MB/s |
|---|---|---|---|---|
| one copy | 1 | 1 | 61.3 (55.8 to 63.4) | 191.3 (169.4 to 221.0) |
| one copy | 2 | 1 | 87.7 (78.3 to 92.1) | 213.0 (209.5 to 216.2) |
| one copy | 3 | 1 | 100.2 (93.0 to 102.9) | 210.7 (199.8 to 221.8) |
| one copy | 4 | 1 | 101.1 (87.5 to 107.9) | 214.9 (201.2 to 219.8) |
| one copy | 5 | 1 | 104.8 (91.6 to 112.2) | 217.3 (207.2 to 222.8) |
| one copy | 6 | 1 | 106.3 (96.7 to 111.2) | 216.7 (211.9 to 222.7) |
| min(3, nodes) copies | 1 | 1 | 62.8 (60.0 to 64.9) | 205.3 (192.9 to 214.0) |
| min(3, nodes) copies | 2 | 2 | 43.0 (26.9 to 52.6) | 95.1 (59.9 to 122.3) |
| min(3, nodes) copies | 3 | 3 | 22.7 (0.0 to 42.5) | 63.4 (0.0 to 119.3) |
| min(3, nodes) copies | 4 | 3 | 43.6 (42.4 to 44.3) | 116.1 (108.0 to 120.4) |
| min(3, nodes) copies | 5 | 3 | 40.2 (39.4 to 41.0) | 119.6 (113.7 to 121.9) |
| min(3, nodes) copies | 6 | 3 | 44.4 (42.8 to 45.6) | 120.2 (118.5 to 121.6) |

## E4: replication overhead (256 MB, 6 nodes)

| copies N | upload MB/s | upload s | download MB/s | disk MB |
|---|---|---|---|---|
| 1 | 100.0 (82.1 to 107.6) | 2.59 (2.38 to 3.12) | 204.9 (182.4 to 212.6) | 256 |
| 2 | 63.4 (59.2 to 65.0) | 4.05 (3.94 to 4.33) | 119.1 (115.7 to 122.5) | 512 |
| 3 | 45.1 (42.5 to 46.0) | 5.67 (5.56 to 6.02) | 118.2 (110.5 to 121.3) | 768 |

## E5: crash recovery time (node 3)

| file MB | chunks on node | detection (s) | repair (s) | total (s) | repair MB/s |
|---|---|---|---|---|---|
| 64 | 32 | 2.30 (2.23 to 2.41) | 0.48 (0.46 to 0.51) | 2.78 (2.71 to 2.88) | 67.1 (62.7 to 69.3) |
| 128 | 64 | 2.82 (2.75 to 2.94) | 0.89 (0.84 to 0.94) | 3.71 (3.65 to 3.78) | 71.6 (68.3 to 76.2) |
| 256 | 128 | 2.81 (2.48 to 3.00) | 1.74 (1.71 to 1.79) | 4.55 (4.27 to 4.76) | 73.4 (71.4 to 74.7) |

