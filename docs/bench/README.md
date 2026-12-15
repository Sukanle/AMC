# AMC Benchmarks

<p align="center">
  English · <a href="README_ZH.md">中文</a>
</p>

This section records AMC's performance baselines, scaling behaviour and regression gates. It is evidence for the optimization plan, not a marketing page: every number below comes from a Release build, a pinned P-core set and Google Benchmark JSON.

> Baselines: the Linux tables record **v0.3.2 / 2026-11-07**; the Windows section records the **devel 84f9b2b / 2026-12-03** snapshot. The tree includes the C++ frontend/backend split, shared CodeIn/Codegen helpers, OPT-4/OPT-6/OPT-7, the single-file cache rework, the target-aware Rust FFI surface and the length-prefixed function identity / call-ABI records.

## What is measured

| Suite     | Executable                         | What it answers                                                        |
| --------- | ---------------------------------- | ---------------------------------------------------------------------- |
| Pass      | `amc-pass-perf-bench`              | semantic/ABI verification, lowering, compatibility, full pipeline      |
| Artifact  | `amc-artifact-perf-bench`          | `.abix` read/write, sidecar load cost, metadata, materialization       |
| Cache     | `amc-cache-perf-bench`             | cold store, hit/miss, dependency invalidation, concurrent lookup       |
| Query     | `amc-query-perf-bench`             | type/function lookup, text/JSON rendering, LLM context                 |
| Multifile | `amc-multifile-perf-bench`         | in-process read-only artifact load with a thread pool (reference only) |
| External  | `tools/run_multiprocess_bench.py`  | build-system model: N independent `amc` processes                      |
| Stress    | `tools/stress_concurrent_build.py` | concurrent `amc build` with one shared cache                           |

## Method

- Release build, `mcpplibs.mtest` bench (`mcpp test -p skl.amc.perf --profile release`); the original pass/artifact/query tables use 3 repetitions, the cache retest and the 2026-12-03 Windows baseline use 5.
- CPU affinity restricted to the P-core set.
- Values are **wall time** (`real_time`). `cpu_time` is not used for multi-threaded or multi-process cases because it only counts the calling thread.
- Inputs are generated deterministically by each fixture. Page cache is warm; this measures AMC, not cold disk I/O.
- The tables below were measured with 5k/20k entities; `packages/perf` runs the same cases at 2k/8k so the workspace test stays cheap.
- `mcpp test -p skl.amc.perf` runs the suite as part of the workspace test; each measurement takes three 2 ms samples there.
- The 2026-11-07 Linux retest kept Pass, Artifact, Query and Multifile within ±3%, so those tables keep the 2026-11-06 values; only Cache is updated. Absolute values still drift with compiler, CPU and governor.

Reproduce:

```bash
mcpp test -p skl.amc.perf --profile release

python tools/run_multiprocess_bench.py \
  --artifact <build-dir>/counter.abix   # from: amc build -c packages/aue/Counter.abic.toml \
  --instances 1 2 4 8 16
python tools/stress_concurrent_build.py \
  --config packages/aue/Counter.abic.toml --instances 8 --cold-rounds 2 --warm-rounds 4
```

## Pass pipeline

5k / 20k entities, P-core, mean wall time:

| Benchmark      |       5k |       20k | 4x input |
| -------------- | -------: | --------: | -------: |
| SemanticVerify | 0.724 ms |  3.158 ms |    4.36x |
| AbiVerify      | 1.260 ms |  5.581 ms |    4.43x |
| Lowering       | 1.995 ms | 10.080 ms |    5.05x |
| LoweringVerify | 2.869 ms | 13.296 ms |    4.63x |
| FullPipeline   | 4.698 ms | 21.150 ms |    4.50x |
| Compatibility  | 3.576 ms | 15.518 ms |    4.34x |

Interpretation:

- The former O(n²) paths are gone. A 4x input increase now costs 4.3–5.1x.
- Lowering is the steepest stage (5.05x) but still inside the `≤ 6x` gate.
- FullPipeline tracks Lowering plus verification; 20k is ~21 ms on P-cores.

## Artifact and sidecars

5k / 10k entities:

| Benchmark           |        5k |        10k | 2x input |
| ------------------- | --------: | ---------: | -------: |
| WriteAbix           | 20.229 ms |  42.486 ms |    2.10x |
| ReadAbix            | 17.021 ms |  38.404 ms |    2.26x |
| LoadArtifact (full) | 91.358 ms | 197.657 ms |    2.16x |
| LoadAbiOnly         | 16.507 ms |  37.401 ms |    2.27x |
| LoadWithSemantic    | 61.275 ms | 133.081 ms |    2.17x |
| LoadWithLowering    | 55.130 ms | 108.595 ms |    1.97x |
| BuildMetadata       |  1.566 ms |   3.198 ms |    2.04x |
| VerifyMetadata      |  1.036 ms |   2.063 ms |    1.99x |
| ModuleFromRegion    |  0.764 ms |   1.561 ms |    2.04x |
| Materialize         |  0.089 ms |   0.177 ms |    1.99x |
| MaterializeRegion   |  0.853 ms |   1.725 ms |    2.02x |

Sidecar cost is visible at 5k:

```text
LoadAbiOnly       16.5 ms   (≈ ReadAbix 17.0 ms)
+ lowering        55.1 ms
+ semantic        61.3 ms
full load         91.4 ms
```

`LoadOptions` lets backends skip `.semantic`; generation only needs ABI + lowering. `amc build` / `amc verify` keep the full load because they need both sidecars.

## Cache

200 / 1000 entries, P-core, mean wall time. This is the Linux retest after the single-file entry rework and the POSIX `stat` fast path (2026-11-07); pre-rework numbers are in [Optimization history](#optimization-history).

| Benchmark         |      200 |     1000 | 5x input |
| ----------------- | -------: | -------: | -------: |
| StoreCold         | 1.668 ms | 8.444 ms |    5.06x |
| LookupHit         | 1.044 ms | 5.407 ms |    5.18x |
| LookupHitShallow  | 0.723 ms | 3.796 ms |    5.25x |
| LookupMiss        | 0.290 ms | 1.437 ms |    4.96x |
| LookupConcurrent  | 0.371 ms | 1.795 ms |    4.84x |
| VerifyAll         | 0.845 ms | 4.381 ms |    5.18x |
| DependencyChanged |   5.1 µs |   5.1 µs |    1.00x |

New cache cases:

| Benchmark                  |      200 |      1000 |
| -------------------------- | -------: | --------: |
| LookupHitWithDeps (8 deps) | 2.595 ms | 23.735 ms |
| LookupHitLarge / 8 (1 MiB) |        — |  6.515 ms |

Per-entry cost at 1000 entries: `StoreCold` 8.4 µs, `LookupHit` 5.4 µs, shallow hit 3.8 µs, miss 1.4 µs.

The rework replaced the per-key directory with a single versioned entry file, stopped re-reading payloads during publish, opens the entry directly instead of doing a separate existence check, and maps payloads above 64 KiB. A POSIX-only `stat` fast path detects a missing entry before constructing an `ifstream`; Windows keeps direct open because `CreateFile`-based metadata is much more expensive there.

Compared with the pre-rework baseline, `StoreCold` is 45% faster, `VerifyAll` 20% faster and `LookupHit` 10% faster. `LookupMiss/1000` is 1.437 ms versus 1.415 ms (+1.5%, about 0.02 µs per lookup); the POSIX fast path recovered the +15% regression that direct open introduced, at the cost of about 4% on the hit path (5.407 ms versus 5.178 ms with direct open, still below the 6.029 ms pre-rework hit). `LookupMissDiagnose/200` is 52.9 ms and remains a separate diagnostic path that scans manifests.

Cache writes are process-safe: entries are staged in a process-unique temporary file and committed with rename; concurrent writers converge on one entry.

## Query and context

5k / 20k types and functions:

| Benchmark         |        5k |       20k | 4x input |
| ----------------- | --------: | --------: | -------: |
| TypeExact         |    8.2 µs |   26.9 µs |    3.38x |
| TypeSubstring     |   26.7 µs |  102.3 µs |    3.78x |
| TypeHex           |    3.9 µs |   18.1 µs |    4.50x |
| FunctionExact     |   12.6 µs |   41.5 µs |    3.15x |
| TypesText         |  1.794 ms |  7.290 ms |    4.06x |
| TypesJson         |  2.508 ms | 10.284 ms |    4.10x |
| FunctionsText     |  1.555 ms |  6.329 ms |    4.07x |
| FunctionsJson     |  2.962 ms | 12.891 ms |    4.35x |
| ContextLlm        |  9.655 ms | 42.025 ms |    4.35x |
| ContextLlmStream  |  9.705 ms | 40.856 ms |    4.21x |
| ContextJson       | 10.828 ms | 46.660 ms |    4.31x |
| ContextJsonStream | 10.512 ms | 44.699 ms |    4.25x |

Notes:

- Exact name/ID lookup is microseconds; the old unconditional type index was removed.
- Text/JSON/context rendering scales linearly with output size.
- Streaming context avoids materializing the whole document; it is slightly faster and is used by `amc context -o` and stdout.

### Why not `llvm::json::OStream`?

`llvm::json::OStream` was evaluated and rejected for this workload. In a direct comparison it was ~3x slower on short, attribute-heavy objects:

```text
ContextJson / 5k    10.7 ms -> 20.1 ms
TypesJson / 5k       2.5 ms ->  7.6 ms
FunctionsJson / 5k   3.0 ms ->  9.1 ms
```

The final design keeps the manual JSON writer but streams directly into `llvm::raw_ostream`. The string API is a thin wrapper, so callers that need a value keep the old behaviour, while CLI/file output avoids the full copy.

## Multi-file parallelism

AMC does **not** embed a process pool. Like `clang` under Ninja, multi-file throughput comes from the build system launching independent `amc` processes. This keeps global state isolated and avoids a cross-file thread-safety audit.

### External processes

`amc generate` at 1–32 concurrent processes, 5 repetitions:

| instances | mean wall | files/sec | speedup |
| --------: | --------: | --------: | ------: |
|         1 |  14.62 ms |     68.41 |   1.00x |
|         2 |  14.11 ms |    141.72 |   2.07x |
|         4 |  15.14 ms |    264.21 |   3.86x |
|         8 |  14.78 ms |    541.15 |   7.91x |
|        16 |  15.53 ms |   1030.57 |  15.06x |
|        32 |  28.15 ms |   1136.68 |  16.62x |

16 processes track the P-core count; 32 oversubscribes and throughput flattens. The multi-process harness is not CPU-pinned; use it as a scaling indicator, not a P-core absolute.

### Shared cache

Several `amc build` processes, same config, distinct `-B`, one `--cache`:

| instances |     cold |    warm | artifact digest | cache entries |
| --------: | -------: | ------: | --------------- | ------------: |
|         8 | 21.35 ms | 7.41 ms | all identical   |             1 |
|        16 | 19.98 ms | 7.21 ms | all identical   |             1 |

Every process uses a process-unique frontend/verify temporary path. Concurrent writers stage cache entries independently and only one entry is committed; all outputs hash to the same artifact.

### In-process reference

`amc-multifile-perf-bench` also measures a read-only artifact load with `llvm::DefaultThreadPool`:

| files | sequential | thread pool | speedup |
| ----: | ---------: | ----------: | ------: |
|     1 |   3.743 ms |    3.800 ms |   0.98x |
|     2 |   7.399 ms |    4.000 ms |   1.85x |
|     4 |  14.509 ms |    4.180 ms |   3.47x |
|     8 |  28.577 ms |    6.441 ms |   4.44x |
|    16 |  58.329 ms |   10.077 ms |   5.79x |

This is useful evidence that read-only loading has no shared-state hazard, but it is **not** the product model. The product model is external processes.

## Windows baseline (2026-12-03)

Measured on Windows 11 (10.0.26300), Intel i7-14700K (8 P-cores + 12 E-cores, 20 logical CPUs), MinGW/UCRT64 GCC 16.2.0, high-performance power plan, `--pin p`, `--benchmark_repetitions=5` and `--benchmark_min_time=0.2s`. Revision: `devel` 84f9b2b. Raw JSON was written with `--out bench/results/windows-2026-12-03`.

The pass fixture was corrected in the same change. It had used a synthetic signature that `validate` now rejects, which made `AbiVerify` fail at the first function and `FullPipeline` return before lowering. The numbers below are the first valid full-pipeline Windows baseline since the length-prefixed function identity landed.

### Pass (ms, 5k / 20k)

| Benchmark      |     5k |    20k | 4x input | v0.3.2 Windows |         Ratio |
| -------------- | -----: | -----: | -------: | -------------: | ------------: |
| SemanticVerify |  1.124 |  5.094 |    4.53x |  1.048 / 4.863 | 1.07x / 1.05x |
| AbiVerify      |  5.545 | 24.166 |    4.36x |  2.157 / 9.612 | 2.57x / 2.51x |
| Lowering       |  2.717 | 13.587 |    5.00x | 2.617 / 13.903 | 1.04x / 0.98x |
| LoweringVerify |  3.982 | 19.975 |    5.02x | 3.869 / 20.338 | 1.03x / 0.98x |
| FullPipeline   | 10.724 | 47.311 |    4.41x | 6.978 / 31.394 | 1.54x / 1.51x |
| Compatibility  | 13.801 | 60.986 |    4.42x | 3.961 / 17.379 | 3.48x / 3.51x |

`Compatibility` was O(n²) before this run: `compare_call_abi` rebuilt the structural type table and scanned types on every function. Caching the table and the id-to-index map per module reduced `Compatibility/20000` from 5074.6 ms to 61.0 ms and brought the 4x growth from ~22x back to 4.42x.

`AbiVerify` and `FullPipeline` are 2.5x / 1.5x slower than the v0.3.2 Windows figures because `validate` now checks the canonical signature, duplicate identities and duplicate symbols for every function. The curve stays linear (4.36x / 4.41x); the residual constant is string-keyed maps plus `fmt::format` identity keys, not a complexity regression.

### Artifact (ms, 5k / 10k)

| Benchmark         |      5k |     10k | 2x input |    v0.3.2 Windows |         Ratio |
| ----------------- | ------: | ------: | -------: | ----------------: | ------------: |
| WriteAbix         |  62.168 | 132.030 |    2.12x |   25.778 / 57.089 | 2.41x / 2.31x |
| ReadAbix          |  56.390 | 122.445 |    2.17x |   21.592 / 49.257 | 2.61x / 2.49x |
| LoadAbiOnly       |  57.313 | 122.642 |    2.14x |   21.780 / 49.282 | 2.63x / 2.49x |
| LoadWithSemantic  | 112.851 | 247.691 |    2.20x |  76.694 / 171.786 | 1.47x / 1.44x |
| LoadWithLowering  | 108.380 | 244.298 |    2.25x |  76.768 / 170.008 | 1.41x / 1.44x |
| LoadArtifact      | 170.767 | 375.429 |    2.20x | 143.004 / 295.432 | 1.19x / 1.27x |
| BuildMetadata     |   2.503 |   4.923 |    1.97x |     2.424 / 4.890 | 1.03x / 1.01x |
| VerifyMetadata    |   1.053 |   2.095 |    1.99x |     1.045 / 2.087 | 1.01x / 1.00x |
| ModuleFromRegion  |   0.819 |   2.053 |    2.51x |     0.801 / 1.780 | 1.02x / 1.15x |
| Materialize       |   0.093 |   0.196 |    2.11x |     0.092 / 0.188 | 1.01x / 1.04x |
| MaterializeRegion |   0.951 |   2.281 |    2.40x |     0.907 / 1.993 | 1.05x / 1.14x |

Only the `.abix` codec moved: read/write and the ABI-only load are 2.4–2.6x slower, while metadata, region and materialize stay within 1.15x. The delta tracks the larger artifact payload (length-prefixed identities and persisted call-ABI records), not a generic I/O change.

### Cache (ms, 200 / 1000 entries)

| Benchmark                |     200 |    1000 | 5x input |   v0.3.2 Windows |         Ratio |
| ------------------------ | ------: | ------: | -------: | ---------------: | ------------: |
| StoreCold                |  70.951 | 357.406 |    5.04x | 49.340 / 250.868 | 1.44x / 1.42x |
| LookupHit                |  13.176 |  67.788 |    5.15x |   9.405 / 48.017 | 1.40x / 1.41x |
| LookupHitShallow         |   7.872 |  41.805 |    5.31x |   4.435 / 22.798 | 1.77x / 1.83x |
| LookupMiss               |   1.876 |   9.594 |    5.11x |    1.676 / 8.833 | 1.12x / 1.09x |
| LookupConcurrent         |   4.441 |  21.787 |    4.91x |   3.597 / 17.267 | 1.23x / 1.26x |
| VerifyAll                |  11.007 |  56.701 |    5.15x |   9.979 / 51.538 | 1.10x / 1.10x |
| DependencyChanged        |   0.075 |   0.077 |    1.03x |    0.048 / 0.048 |         1.56x |
| LookupMissDiagnose / 200 | 561.741 |       — |        — |              506 |         1.11x |
| LookupHitLarge / 8       |       — |   9.121 |        — |            8.565 |         1.07x |

`LookupHitWithDeps` is reported separately because it follows the host filesystem: 12.660 ms / 89.212 ms for 200 / 1000 entries. The cache stays 1.1–1.8x above the v0.3.2 Windows run, inside the 0.5–1.4x cross-run drift recorded below; NTFS metadata remains the dominant cost. `DependencyChanged` is 48 µs; `LookupMissDiagnose` is the 200-entry diagnostic case and `LookupHitLarge` is 8 × 1 MiB files.

### Query (5k / 20k)

| Benchmark         |        5k |        20k | 4x input |
| ----------------- | --------: | ---------: | -------: |
| TypeExact         |  9.234 µs |  32.041 µs |    3.47x |
| TypeSubstring     | 23.716 µs |  98.308 µs |    4.15x |
| TypeHex           |  5.354 µs |  26.018 µs |    4.86x |
| FunctionExact     | 12.733 µs |  43.414 µs |    3.41x |
| TypesText         |  2.435 ms |  10.307 ms |    4.23x |
| TypesJson         |  3.597 ms |  14.793 ms |    4.11x |
| FunctionsText     |  1.997 ms |   8.812 ms |    4.41x |
| FunctionsJson     |  6.152 ms |  24.903 ms |    4.05x |
| ContextLlm        | 29.733 ms | 139.863 ms |    4.70x |
| ContextLlmStream  | 29.922 ms | 135.886 ms |    4.54x |
| ContextJson       | 32.881 ms | 142.841 ms |    4.34x |
| ContextJsonStream | 30.676 ms | 140.921 ms |    4.59x |

Exact lookups remain microseconds. Rendering and context are roughly 2x the v0.3.2 Windows figures, which matches the larger per-function contract carried by current artifacts; the growth curves stay at 3.4–4.9x for a 4x input.

### Multi-file (in-process reference)

| files | sequential | thread pool | speedup |
| ----: | ---------: | ----------: | ------: |
|     1 |  10.800 ms |   10.452 ms |   1.03x |
|     2 |  20.770 ms |   12.305 ms |   1.69x |
|     4 |  41.805 ms |   15.316 ms |   2.73x |
|     8 |  83.516 ms |   12.884 ms |   6.48x |
|    16 | 166.669 ms |   24.849 ms |   6.71x |

Sequential loading is linear. The thread pool reaches 6.7x at 16 files; the 4-file row is noisy (`sd` 5.5 ms), but the 8/16-file rows show the same read-only safety as the v0.3.2 run.

### Reading the numbers

- Every pass growth gate holds on Windows: pass ≤ 6x and `FullPipeline` / `Compatibility` ≤ 8x.
- The three bands remain: metadata, materialize and exact queries at ~1.0x; most passes, sequential artifact I/O and JSON rendering at 1.2–1.6x; the cache at 1.1–1.8x on this run (NTFS metadata).
- The `Compatibility` fix removed the only super-linear path found by the suite; it is recorded in [Optimization history](#optimization-history).
- Cross-run drift is still larger than most deltas: use same-run ratios, not absolutes, when comparing commits.

### Measurement caveats

- Single run; background load, Defender and NTFS state affect absolutes.
- `sd` is within-run noise. Cross-run drift is 0.5–1.4x.
- Dependency reads follow the host filesystem; `LookupHitWithDeps` is not a stable absolute.
- The benchmark fixtures are synthetic and generated deterministically.

## Optimization history

| Change                                   |           Before |    After |
| ---------------------------------------- | ---------------: | -------: |
| Lowering / 20k                           |         552.7 ms |  10.1 ms |
| FullPipeline / 20k                       |         525.7 ms |  21.2 ms |
| Compatibility / 20k                      |         455.4 ms |  15.5 ms |
| Compatibility / 20k (Windows, O(n²) fix) |        5074.6 ms |  61.0 ms |
| Cache LookupMiss / 1000                  |          1.454 s | 1.415 ms |
| Query FunctionExact / 5k                 |        370.96 µs |  12.6 µs |
| LoadAbiOnly / 5k                         |   91.4 ms (full) |  16.5 ms |
| ContextJsonStream / 20k                  | 46.7 ms (string) |  44.7 ms |
| Cache StoreCold / 1000 (Linux)           |        15.306 ms | 8.444 ms |
| Cache LookupHit / 1000 (Linux)           |         6.029 ms | 5.407 ms |
| Cache VerifyAll / 1000 (Linux)           |         5.459 ms | 4.381 ms |
| Cache LookupHitShallow / 1000 (Linux)    |                — | 3.796 ms |
| Cache LookupMiss / 1000 (Linux)          |         1.415 ms | 1.437 ms |
| Cache StoreCold / 1000 (Windows)         |         533.1 ms | 250.9 ms |
| Cache LookupHit / 1000 (Windows)         |          96.1 ms |  48.0 ms |

The large wins came from removing quadratic scans, then from loading only the sidecars a caller needs, and finally from replacing the per-key cache directory with a single entry file. Parallelism was deliberately the last step.

`LookupMiss/1000` on Linux briefly moved from 1.415 ms to a stable 1.627 ms mean (+15%) after direct open. The POSIX-only `stat` fast path brought it back to 1.437 ms (+1.5%). `LookupHit/1000` is 5.407 ms, about 4% slower than direct open but still 10% faster than pre-rework. `LookupMissDiagnose` remains a separate scan path.

## Regression gates

A performance change is accepted only when:

- `mcpp test` passes;
- Pass 4x input growth stays ≤ 6x;
- FullPipeline 4x growth stays ≤ 8x;
- Compatibility 4x growth stays ≤ 8x;
- Cache miss 5x growth stays ≤ 8x; the POSIX `stat` fast path keeps 1000-entry miss at +1.5% (1.437 ms vs 1.415 ms), while hit remains 10% faster than pre-rework;
- Artifact load and query rendering stay near linear;
- no new failures in `mcpp test -p skl.amc.perf`;
- external multi-process throughput does not regress;
- shared-cache concurrent builds keep identical output digests;
- Windows meets the same growth gates (see "Windows baseline (2026-12-03)").

## Caveats

- These are local P-core measurements, not a cross-machine guarantee.
- Governor, SMT, background load and memory bandwidth affect absolute numbers.
- Windows and Linux absolutes depend on the allocator and filesystem; the cache gap is NTFS metadata cost, not an algorithmic difference. See "Windows baseline (2026-12-03)".
- `LookupMissDiagnose` is intentionally expensive; use the default miss path unless a precise reason is required.
- Multi-threaded benchmarks must be read with `real_time`; `cpu_time` under-reports them.
- The benchmark fixtures are synthetic; real projects may have different include trees, template instantiation costs and I/O patterns.

## Related documents

- [Module boundaries](../architecture/module-boundaries.md)
- [AMC CLI](../amc/amc.md)
- [C++ provider](../lang/cpp/README.md)
- Optimization history is maintained in the repository's internal working notes.
