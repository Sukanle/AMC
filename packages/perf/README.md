# AMC Benchmarks

Performance baselines run by `mcpp test` through `mcpplibs.mtest`:

```bash
mcpp test -p amc.bench --profile release
```

Each file under `tests/bench/` is one `Bench` case. A measurement is named `<case>/<size>` (for example `query/type_exact/20000`), so `mtest analyze bench` keeps sizes apart. The suite keeps its sample budget small (three samples of 2 ms) because it is part of the workspace test run; use `mcpp test -p amc.bench --profile release` for a baseline worth comparing.

| File                       | Measures                                                                               |
| -------------------------- | -------------------------------------------------------------------------------------- |
| `pass_perf_bench.cpp`      | default pipeline stages, compatibility comparison                                      |
| `artifact_perf_bench.cpp`  | write/read, load with and without side files, metadata region, materialization         |
| `query_perf_bench.cpp`     | exact/substring/hex lookup, text/JSON rendering, context documents                     |
| `cache_perf_bench.cpp`     | cold stores, verified hits, source/dependency misses, concurrent readers, verification |
| `multifile_perf_bench.cpp` | sequential and thread-pool load of N artifacts                                         |

The sizes here are the ones `mcpp test` runs at `-O0` (2k/8k entities, 100/500 cache entries, up to 8 files): enough to catch a regression, small enough that the workspace test stays under a minute. `docs/bench/README.md` records the baselines measured with the larger inputs.
