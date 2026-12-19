# Testing & Experiments

> Status: **planned**. Fill in the method details and results as each experiment is run (Phase 5).
> Raw results go to `experiments/<name>/results.csv` and plots to `experiments/<name>/*.png`.

## Functional tests (continuous)
- Backend: `pytest` in `dashboard/backend` (currently: `/health`).
- Core: test executables in `core/tests/` (Phase 1+): chunking round-trip, SHA-256 known vectors, quorum logic.
- End-to-end: upload a file, download it, and compare SHA-256 with the original.

## E1: Pre-emptive replication vs reactive repair (main experiment)
- **Setup:** store 256 MB of files. Schedule a 60 s power cut of zones B and C.
- **Runs:** (a) schedule feature **off**: repair only after heartbeat timeout; (b) feature **on**: 30 s lead time.
- **Measure:** time each chunk spends with fewer than 2 live copies (under-replicated chunk-seconds); number of reads that are degraded (only 1 copy) or failed during the cut.
- **Expectation:** (b) has close to zero under-replicated time and no failed reads.

## E2: OpenMP hashing speedup
- Hash 256 MB of chunks with 1, 2, 4 and 8 threads (`OMP_NUM_THREADS`).
- Report time, speedup `T1/Tp` and efficiency.

## E3: Scaling with storage nodes
- Upload/download throughput with 1–6 storage nodes (`mpiexec -n 2..7`).

## E4: Replication overhead
- Upload time with replication factor 1, 2 and 3, to show what fault tolerance costs.

## E5: Crash recovery time
- Crash one node holding X MB. Measure time from crash to all chunks back at 3 replicas: detection (about 3 s) plus copying.

## Results

| Exp | Date | Result summary | Data |
|---|---|---|---|
| E1 | | | |
| E2 | | | |
| E3 | | | |
| E4 | | | |
| E5 | | | |
