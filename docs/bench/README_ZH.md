# AMC 基准测试

<p align="center">
  中文 · <a href="README.md">English</a>
</p>

本节记录 AMC 的性能基线、扩展性和回归门槛。它是优化计划的证据，不是宣传页：下面所有数字都来自 Release 构建、固定 P-core 集合和 Google Benchmark JSON。

> 基线快照：**v0.3.2 / 2026-11-07**。代码包含 C++ 前端/后端拆分、共享 CodeIn/Codegen、OPT-4/OPT-6/OPT-7、单文件 cache 重构和 target-aware Rust FFI surface。v0.3.3 不改变被测路径，因此没有重新跑基线。

## 测什么

| 套件      | 可执行文件                         | 回答的问题                                            |
| --------- | ---------------------------------- | ----------------------------------------------------- |
| Pass      | `amc-pass-perf-bench`              | semantic/ABI 验证、lowering、兼容性、完整流水线       |
| Artifact  | `amc-artifact-perf-bench`          | `.abix` 读写、sidecar 加载成本、metadata、materialize |
| Cache     | `amc-cache-perf-bench`             | 冷写入、hit/miss、依赖失效、并发查询                  |
| Query     | `amc-query-perf-bench`             | 类型/函数查询、text/JSON 渲染、LLM context            |
| Multifile | `amc-multifile-perf-bench`         | 单进程线程池只读 Artifact load（仅对照）              |
| External  | `tools/run_multiprocess_bench.py`  | 构建系统模型：N 个独立 `amc` 进程                     |
| Stress    | `tools/stress_concurrent_build.py` | 多个 `amc build` 共享一个 cache                       |

## 方法

- Release 构建，Google Benchmark，`--benchmark_min_time=0.2s`；原始 Pass/Artifact/Query 表格使用 3 次重复，cache 复测与 Windows 对照使用 5 次。
- CPU 亲和性限制在 P-core 集合（`tools/run_bench.py --pin p`）。
- 使用 **wall time**（`real_time`）。多线程/多进程场景不使用 `cpu_time`，因为它只统计调用线程。
- 输入由 fixture 确定性生成；page cache 是热的，测的是 AMC 而不是冷磁盘 I/O。
- `ctest -L perf` 运行每个套件的 0.05s 短冒烟版本。
- 2026-11-07 的 Linux 复测中 Pass、Artifact、Query、Multifile 均在 ±3% 内，因此这些表格保留 2026-11-06 数据；只有 Cache 更新。绝对值仍会随编译器、CPU 和 governor 漂移。

复现：

```bash
cmake -S . -B build/Release -DCMAKE_BUILD_TYPE=Release -DAMC_BUILD_BENCHMARKS=ON
cmake --build build/Release --parallel

python tools/run_bench.py --pin p --repetitions 5 --out build/bench
python tools/run_multiprocess_bench.py \
  --artifact <build-dir>/counter.abix   # from: amc build -c packages/aue/Counter.abic.toml \
  --instances 1 2 4 8 16
python tools/stress_concurrent_build.py \
  --config packages/aue/Counter.abic.toml --instances 8 --cold-rounds 2 --warm-rounds 4
```

## Pass 流水线

5k / 20k 实体，P-core，mean wall time：

| Benchmark      |       5k |       20k | 4x 输入 |
| -------------- | -------: | --------: | ------: |
| SemanticVerify | 0.724 ms |  3.158 ms |   4.36x |
| AbiVerify      | 1.260 ms |  5.581 ms |   4.43x |
| Lowering       | 1.995 ms | 10.080 ms |   5.05x |
| LoweringVerify | 2.869 ms | 13.296 ms |   4.63x |
| FullPipeline   | 4.698 ms | 21.150 ms |   4.50x |
| Compatibility  | 3.576 ms | 15.518 ms |   4.34x |

解读：

- 之前的 O(n²) 路径已经消失。4x 输入现在只需 4.3–5.1x。
- Lowering 是增长最陡的阶段（5.05x），但仍低于 `≤ 6x` 门槛。
- FullPipeline 约等于 Lowering + 验证；20k 在 P-core 上约 21 ms。

## Artifact 与 sidecar

5k / 10k 实体：

| Benchmark            |        5k |        10k | 2x 输入 |
| -------------------- | --------: | ---------: | ------: |
| WriteAbix            | 20.229 ms |  42.486 ms |   2.10x |
| ReadAbix             | 17.021 ms |  38.404 ms |   2.26x |
| LoadArtifact（full） | 91.358 ms | 197.657 ms |   2.16x |
| LoadAbiOnly          | 16.507 ms |  37.401 ms |   2.27x |
| LoadWithSemantic     | 61.275 ms | 133.081 ms |   2.17x |
| LoadWithLowering     | 55.130 ms | 108.595 ms |   1.97x |
| BuildMetadata        |  1.566 ms |   3.198 ms |   2.04x |
| VerifyMetadata       |  1.036 ms |   2.063 ms |   1.99x |
| ModuleFromRegion     |  0.764 ms |   1.561 ms |   2.04x |
| Materialize          |  0.089 ms |   0.177 ms |   1.99x |
| MaterializeRegion    |  0.853 ms |   1.725 ms |   2.02x |

5k 时 sidecar 成本：

```text
LoadAbiOnly       16.5 ms   (≈ ReadAbix 17.0 ms)
+ lowering        55.1 ms
+ semantic        61.3 ms
full load         91.4 ms
```

`LoadOptions` 允许 backend 跳过 `.semantic`；生成路径只需要 ABI + lowering。`amc build` / `amc verify` 保留完整加载，因为它们需要两个 sidecar。

## Cache

200 / 1000 条目，P-core，mean wall time。这是单文件 entry 重构和 POSIX `stat` 快速路径之后的 Linux 复测（2026-11-07）；重构前数据见[优化历史](#优化历史)。

| Benchmark         |      200 |     1000 | 5x 输入 |
| ----------------- | -------: | -------: | ------: |
| StoreCold         | 1.668 ms | 8.444 ms |   5.06x |
| LookupHit         | 1.044 ms | 5.407 ms |   5.18x |
| LookupHitShallow  | 0.723 ms | 3.796 ms |   5.25x |
| LookupMiss        | 0.290 ms | 1.437 ms |   4.96x |
| LookupConcurrent  | 0.371 ms | 1.795 ms |   4.84x |
| VerifyAll         | 0.845 ms | 4.381 ms |   5.18x |
| DependencyChanged |   5.1 µs |   5.1 µs |   1.00x |

新增 cache 用例：

| Benchmark                   |      200 |      1000 |
| --------------------------- | -------: | --------: |
| LookupHitWithDeps（8 依赖） | 2.595 ms | 23.735 ms |
| LookupHitLarge / 8（1 MiB） |        — |  6.515 ms |

1000 条目时单条目成本：`StoreCold` 8.4 µs、`LookupHit` 5.4 µs、 shallow hit 3.8 µs、miss 1.4 µs。

重构内容：per-key 目录改为单个版本化 entry 文件；发布时不再读回 payload； lookup 直接打开 entry；64 KiB 以上 payload 使用 mmap。POSIX 上增加 `stat` 快速路径，在构造 `ifstream` 前判断 entry 是否存在；Windows 保留直接打开，因为 `CreateFile` 元数据操作更贵。

相对重构前基线：`StoreCold` 快 45%，`VerifyAll` 快 20%，`LookupHit` 快 10%。`LookupMiss/1000` 为 1.437 ms，重构前为 1.415 ms（+1.5%，约 0.02 µs/lookup）。 POSIX 快速路径补回了直接打开带来的 +15% 回归，代价是命中路径约 +4% （5.407 ms vs 直接打开的 5.178 ms，但仍低于重构前的 6.029 ms）。`LookupMissDiagnose/200` 为 52.9 ms，仍是独立的诊断路径，会扫描 manifest。

cache 写入是进程安全的：entry 先写入进程唯一临时文件，再用 rename 提交；并发写入最终只保留一个 entry。

## Query 与 context

5k / 20k 类型和函数：

| Benchmark         |        5k |       20k | 4x 输入 |
| ----------------- | --------: | --------: | ------: |
| TypeExact         |    8.2 µs |   26.9 µs |   3.38x |
| TypeSubstring     |   26.7 µs |  102.3 µs |   3.78x |
| TypeHex           |    3.9 µs |   18.1 µs |   4.50x |
| FunctionExact     |   12.6 µs |   41.5 µs |   3.15x |
| TypesText         |  1.794 ms |  7.290 ms |   4.06x |
| TypesJson         |  2.508 ms | 10.284 ms |   4.10x |
| FunctionsText     |  1.555 ms |  6.329 ms |   4.07x |
| FunctionsJson     |  2.962 ms | 12.891 ms |   4.35x |
| ContextLlm        |  9.655 ms | 42.025 ms |   4.35x |
| ContextLlmStream  |  9.705 ms | 40.856 ms |   4.21x |
| ContextJson       | 10.828 ms | 46.660 ms |   4.31x |
| ContextJsonStream | 10.512 ms | 44.699 ms |   4.25x |

说明：

- 精确 name/ID 查询是微秒级；旧的无条件 type index 已移除。
- text/JSON/context 渲染随输出规模线性增长。
- streaming context 避免一次性物化完整文档，略快，并被 `amc context -o` 和 stdout 使用。

### 为什么不用 `llvm::json::OStream`？

我们评估过 `llvm::json::OStream`，但在这个 workload 上它约慢 3x，原因是大量短属性和临时字符串：

```text
ContextJson / 5k    10.7 ms -> 20.1 ms
TypesJson / 5k       2.5 ms ->  7.6 ms
FunctionsJson / 5k   3.0 ms ->  9.1 ms
```

最终保留手动 JSON writer，但直接写入 `llvm::raw_ostream`。string API 是薄包装，需要返回值的调用方行为不变；CLI/文件输出避免完整拷贝。

## 多文件并行

AMC **不内嵌进程池**。与 Ninja 启动多个 `clang` 一样，多文件吞吐由构建系统启动多个独立 `amc` 进程完成。这样隔离全局状态，也避免跨文件线程安全审计。

### 外部进程

`amc generate` 1–32 并发进程，5 次重复：

| instances | mean wall | files/sec | speedup |
| --------: | --------: | --------: | ------: |
|         1 |  14.62 ms |     68.41 |   1.00x |
|         2 |  14.11 ms |    141.72 |   2.07x |
|         4 |  15.14 ms |    264.21 |   3.86x |
|         8 |  14.78 ms |    541.15 |   7.91x |
|        16 |  15.53 ms |   1030.57 |  15.06x |
|        32 |  28.15 ms |   1136.68 |  16.62x |

16 进程与 P-core 数量匹配；32 进程超配，吞吐开始变平。多进程 harness 没有显式 CPU pinning；把它当作扩展性指标，而不是 P-core 绝对值。

### 共享 cache

多个 `amc build`，同一 config，不同 `-B`，同一 `--cache`：

| instances |     cold |    warm | artifact digest | cache entries |
| --------: | -------: | ------: | --------------- | ------------: |
|         8 | 21.35 ms | 7.41 ms | 全部一致        |             1 |
|        16 | 19.98 ms | 7.21 ms | 全部一致        |             1 |

每个进程使用唯一的 frontend/verify 临时路径。并发 writer 独立暂存 cache entry，最终只提交一个；所有输出 hash 一致。

### 单进程内对照

`amc-multifile-perf-bench` 也用 `llvm::DefaultThreadPool` 测量只读 artifact load：

| files | sequential | thread pool | speedup |
| ----: | ---------: | ----------: | ------: |
|     1 |   3.743 ms |    3.800 ms |   0.98x |
|     2 |   7.399 ms |    4.000 ms |   1.85x |
|     4 |  14.509 ms |    4.180 ms |   3.47x |
|     8 |  28.577 ms |    6.441 ms |   4.44x |
|    16 |  58.329 ms |   10.077 ms |   5.79x |

这证明只读加载没有共享状态风险，但**不是产品模型**。产品模型是外部进程。

## Windows 基线（2026-12-03）

测量环境：Windows 11（10.0.26300）、Intel i7-14700K（8 P-core + 12 E-core，20 逻辑核）、MinGW/UCRT64 GCC 16.2.0、高性能电源计划、`--pin p`、`--benchmark_repetitions=5`、`--benchmark_min_time=0.2s`。版本：`devel` 84f9b2b。原始 JSON 使用 `--out bench/results/windows-2026-12-03` 写出。

同一次改动修正了 pass fixture：它原先使用合成签名，`validate` 现在会拒绝，导致 `AbiVerify` 在第一个函数处失败、`FullPipeline` 在 lowering 前返回。下表是长度前缀函数 identity 落地后第一份有效的 Windows 完整流水线基线。

### Pass（ms，5k / 20k）

| Benchmark      |     5k |    20k | 4x 输入 | v0.3.2 Windows |          倍数 |
| -------------- | -----: | -----: | ------: | -------------: | ------------: |
| SemanticVerify |  1.124 |  5.094 |   4.53x |  1.048 / 4.863 | 1.07x / 1.05x |
| AbiVerify      |  5.545 | 24.166 |   4.36x |  2.157 / 9.612 | 2.57x / 2.51x |
| Lowering       |  2.717 | 13.587 |   5.00x | 2.617 / 13.903 | 1.04x / 0.98x |
| LoweringVerify |  3.982 | 19.975 |   5.02x | 3.869 / 20.338 | 1.03x / 0.98x |
| FullPipeline   | 10.724 | 47.311 |   4.41x | 6.978 / 31.394 | 1.54x / 1.51x |
| Compatibility  | 13.801 | 60.986 |   4.42x | 3.961 / 17.379 | 3.48x / 3.51x |

本次运行前 `Compatibility` 是 O(n²)：`compare_call_abi` 对每个函数都重建结构类型表并线性扫描类型。按模块缓存类型表和 id-to-index 映射后，`Compatibility/20000` 从 5074.6 ms 降到 61.0 ms，4x 增长从约 22x 回到 4.42x。

`AbiVerify` / `FullPipeline` 比 v0.3.2 Windows 慢 2.5x / 1.5x，因为 `validate` 现在对每个函数检查规范签名、重复 identity 和重复 symbol。曲线仍是线性的（4.36x / 4.41x）；剩余常数来自字符串 key 的 map 和 `fmt::format` identity key，不是复杂度回归。

### Artifact（ms，5k / 10k）

| Benchmark         |      5k |     10k | 2x 输入 |    v0.3.2 Windows |          倍数 |
| ----------------- | ------: | ------: | ------: | ----------------: | ------------: |
| WriteAbix         |  62.168 | 132.030 |   2.12x |   25.778 / 57.089 | 2.41x / 2.31x |
| ReadAbix          |  56.390 | 122.445 |   2.17x |   21.592 / 49.257 | 2.61x / 2.49x |
| LoadAbiOnly       |  57.313 | 122.642 |   2.14x |   21.780 / 49.282 | 2.63x / 2.49x |
| LoadWithSemantic  | 112.851 | 247.691 |   2.20x |  76.694 / 171.786 | 1.47x / 1.44x |
| LoadWithLowering  | 108.380 | 244.298 |   2.25x |  76.768 / 170.008 | 1.41x / 1.44x |
| LoadArtifact      | 170.767 | 375.429 |   2.20x | 143.004 / 295.432 | 1.19x / 1.27x |
| BuildMetadata     |   2.503 |   4.923 |   1.97x |     2.424 / 4.890 | 1.03x / 1.01x |
| VerifyMetadata    |   1.053 |   2.095 |   1.99x |     1.045 / 2.087 | 1.01x / 1.00x |
| ModuleFromRegion  |   0.819 |   2.053 |   2.51x |     0.801 / 1.780 | 1.02x / 1.15x |
| Materialize       |   0.093 |   0.196 |   2.11x |     0.092 / 0.188 | 1.01x / 1.04x |
| MaterializeRegion |   0.951 |   2.281 |   2.40x |     0.907 / 1.993 | 1.05x / 1.14x |

只有 `.abix` 编解码变了：读写和 ABI-only 加载慢 2.4–2.6x，而 metadata、region 和 materialize 仍在 1.15x 内。差异对应更大的 artifact payload（长度前缀 identity 和持久化 call-ABI 记录），不是通用 I/O 变化。

### Cache（ms，200 / 1000 条目）

| Benchmark                |     200 |    1000 | 5x 输入 |   v0.3.2 Windows |          倍数 |
| ------------------------ | ------: | ------: | ------: | ---------------: | ------------: |
| StoreCold                |  70.951 | 357.406 |   5.04x | 49.340 / 250.868 | 1.44x / 1.42x |
| LookupHit                |  13.176 |  67.788 |   5.15x |   9.405 / 48.017 | 1.40x / 1.41x |
| LookupHitShallow         |   7.872 |  41.805 |   5.31x |   4.435 / 22.798 | 1.77x / 1.83x |
| LookupMiss               |   1.876 |   9.594 |   5.11x |    1.676 / 8.833 | 1.12x / 1.09x |
| LookupConcurrent         |   4.441 |  21.787 |   4.91x |   3.597 / 17.267 | 1.23x / 1.26x |
| VerifyAll                |  11.007 |  56.701 |   5.15x |   9.979 / 51.538 | 1.10x / 1.10x |
| DependencyChanged        |   0.075 |   0.077 |   1.03x |    0.048 / 0.048 |         1.56x |
| LookupMissDiagnose / 200 | 561.741 |       — |       — |              506 |         1.11x |
| LookupHitLarge / 8       |       — |   9.121 |       — |            8.565 |         1.07x |

`LookupHitWithDeps` 单独列出，因为它受宿主文件系统影响：200 / 1000 条目为 12.660 ms / 89.212 ms。cache 比 v0.3.2 Windows 高 1.1–1.8x，仍在下方记录的 0.5–1.4x 跨 run 漂移内；NTFS 元数据仍是主要成本。`DependencyChanged` 为 48 µs；`LookupMissDiagnose` 是 200 条目的诊断用例，`LookupHitLarge` 是 8 个 1 MiB 文件。

### Query（5k / 20k）

| Benchmark         |        5k |        20k | 4x 输入 |
| ----------------- | --------: | ---------: | ------: |
| TypeExact         |  9.234 µs |  32.041 µs |   3.47x |
| TypeSubstring     | 23.716 µs |  98.308 µs |   4.15x |
| TypeHex           |  5.354 µs |  26.018 µs |   4.86x |
| FunctionExact     | 12.733 µs |  43.414 µs |   3.41x |
| TypesText         |  2.435 ms |  10.307 ms |   4.23x |
| TypesJson         |  3.597 ms |  14.793 ms |   4.11x |
| FunctionsText     |  1.997 ms |   8.812 ms |   4.41x |
| FunctionsJson     |  6.152 ms |  24.903 ms |   4.05x |
| ContextLlm        | 29.733 ms | 139.863 ms |   4.70x |
| ContextLlmStream  | 29.922 ms | 135.886 ms |   4.54x |
| ContextJson       | 32.881 ms | 142.841 ms |   4.34x |
| ContextJsonStream | 30.676 ms | 140.921 ms |   4.59x |

精确查询仍是微秒级。渲染与 context 约为 v0.3.2 Windows 的 2x，与当前 artifact 每个函数携带更多契约一致；4x 输入下的增长保持在 3.4–4.9x。

### 多文件（单进程对照）

| files | sequential | thread pool | speedup |
| ----: | ---------: | ----------: | ------: |
|     1 |  10.800 ms |   10.452 ms |   1.03x |
|     2 |  20.770 ms |   12.305 ms |   1.69x |
|     4 |  41.805 ms |   15.316 ms |   2.73x |
|     8 |  83.516 ms |   12.884 ms |   6.48x |
|    16 | 166.669 ms |   24.849 ms |   6.71x |

顺序加载是线性的。线程池在 16 文件时达到 6.7x；4 文件行噪声较大（`sd` 5.5 ms），但 8/16 文件行与 v0.3.2 一样证明只读加载没有共享状态风险。

### 读法

- Windows 上所有 pass 增长门槛成立：pass ≤ 6x，`FullPipeline` / `Compatibility` ≤ 8x。
- 三档常数不变：metadata、materialize 和精确查询约 1.0x；大多数 pass、顺序 artifact I/O 和 JSON 渲染 1.2–1.6x；本次 cache 为 1.1–1.8x（NTFS 元数据）。
- `Compatibility` 修复移除了套件发现的唯一超线性路径，记录在[优化历史](#优化历史)。
- 跨 run 漂移仍大于多数差异：比较 commit 时优先看同 run 比值，而不是绝对值。

### 测量注意事项

- 单次 run；后台负载、Defender 和 NTFS 状态会影响绝对值。
- `sd` 是同 run 噪声；跨 run 漂移为 0.5–1.4x。
- 依赖读取受宿主文件系统影响；`LookupHitWithDeps` 不是稳定绝对值。
- fixture 是合成负载，由确定性生成器构造。

## 优化历史

| 变更                                       |              之前 |     之后 |
| ------------------------------------------ | ----------------: | -------: |
| Lowering / 20k                             |          552.7 ms |  10.1 ms |
| FullPipeline / 20k                         |          525.7 ms |  21.2 ms |
| Compatibility / 20k                        |          455.4 ms |  15.5 ms |
| Compatibility / 20k（Windows，O(n²) 修复） |         5074.6 ms |  61.0 ms |
| Cache LookupMiss / 1000                    |           1.454 s | 1.415 ms |
| Query FunctionExact / 5k                   |         370.96 µs |  12.6 µs |
| LoadAbiOnly / 5k                           |   91.4 ms（full） |  16.5 ms |
| ContextJsonStream / 20k                    | 46.7 ms（string） |  44.7 ms |
| Cache StoreCold / 1000（Linux）            |         15.306 ms | 8.444 ms |
| Cache LookupHit / 1000（Linux）            |          6.029 ms | 5.407 ms |
| Cache VerifyAll / 1000（Linux）            |          5.459 ms | 4.381 ms |
| Cache LookupHitShallow / 1000（Linux）     |                 — | 3.796 ms |
| Cache LookupMiss / 1000（Linux）           |          1.415 ms | 1.437 ms |
| Cache StoreCold / 1000（Windows）          |          533.1 ms | 250.9 ms |
| Cache LookupHit / 1000（Windows）          |           96.1 ms |  48.0 ms |

主要收益来自移除二次扫描、按需加载 sidecar，以及把 per-key cache 目录改为单个 entry 文件。并行化被刻意放在最后。

Linux 的 `LookupMiss/1000` 在直接打开 entry 后曾从 1.415 ms 变为稳定的 1.627 ms 均值（+15%）。POSIX 专用 `stat` 快速路径把它补回到 1.437 ms（+1.5%）。`LookupHit/1000` 为 5.407 ms，比直接打开慢约 4%，但仍比重构前的 6.029 ms 快 10%。`LookupMissDiagnose` 仍是独立的扫描诊断路径。

## 回归门槛

性能改动只有满足以下条件才接受：

- `ctest` 通过（当前 52/52）且 `boundary --strict` 通过；
- Pass 4x 输入增长 ≤ 6x；
- FullPipeline 4x 增长 ≤ 8x；
- Compatibility 4x 增长 ≤ 8x；
- Cache miss 5x 增长 ≤ 8x；POSIX `stat` 快速路径把 1000 条目 miss 控制在 +1.5%（1.437 ms vs 1.415 ms），hit 仍比重构前快 10%；
- Artifact load 和 query 渲染保持接近线性；
- `tools/run_bench.py` 无新增失败；
- 外部多进程吞吐不退化；
- 共享 cache 并发构建输出 digest 一致；
- Windows 上同样满足上述斜率门槛（见「Windows 基线（2026-12-03）」）。

## 注意事项

- 这些是本地 P-core 测量，不保证跨机器一致。
- governor、SMT、后台负载和内存带宽会影响绝对值。
- Windows 与 Linux 的绝对值受分配器和文件系统影响；cache 差距是 NTFS 元数据成本，不是算法差异，详见「Windows 基线（2026-12-03）」。
- `LookupMissDiagnose` 故意昂贵；除非需要精确原因，否则使用默认 miss 路径。
- 多线程 benchmark 必须看 `real_time`；`cpu_time` 会低估。
- fixture 是合成负载；真实项目的 include 树、模板实例化和 I/O 可能不同。

## 相关文档

- [模块边界](../architecture/module-boundaries_zh.md)
- [AMC CLI](../amc/amc_zh.md)
- [C++ provider](../lang/cpp/README_ZH.md)
- 优化历史记录在仓库内部工作笔记中。
