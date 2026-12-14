# Killer demo：zlib 跨四种语言

<p align="center">
  中文 · <a href="killer-demo.md">English</a>
</p>

> 这是**源码到契约**的 demo：契约从本仓库的 provider 源码中提取。无源码的对照面——系统 header 加一个已经交付的二进制——见[棕地 demo](brownfield-demo_zh.md)。两者走同一条 `amc build` → `.abix` → `amc generate` 路径，区别只在于契约事实的来源。

一个 provider 源码（zlib 之上的一层薄 C ABI shim）、一个 `.abix` artifact、四个消费者，外加三种失败演示：

```text
C++ provider shim (zlib)
      │  amc build
      ▼
  killer.abix
  ├── C++ consumer   (amc generate -l cpp + 生成的 static_assert)
  ├── Rust consumer  (amc generate -l rust)
  ├── Zig consumer   (amc generate -l zig)
  └── Lua consumer   (amc generate -l lua --lua-ffi + LuaJIT FFI)
```

从普通构建运行：

```bash
ctest --test-dir build -R amc-killer-demo-test --output-on-failure
```

或直接运行：

```bash
python3 packages/tests/python/killer/killer_demo_test.py target/*/bin/cli .
```

## 演示内容

### 1. 一个契约，四个消费者

Provider 是 zlib 之上的薄 C ABI：

```c
struct KillerStats { uint32_t input_bytes; uint32_t output_bytes; uint64_t checksum; };
uint32_t killer_crc32(abix_span_u8 data);
int32_t  killer_verify(abix_span_u8 data);
int32_t  killer_compress(...);
int32_t  killer_uncompress(...);
KillerStats killer_last_stats(void);
```

C++、Rust、Zig、Lua 四个消费者对同一段 10 字节数据做压缩/解压，并检查 `KillerStats`。C++ 消费者包含生成的 `amc_abi_check.hpp`，`static_assert` 在 `main` 之前运行。

Rust 消费者使用生成的 `safe` facade，而不是裸指针包装。`abix_span_u8` 参数会变成 `&[u8]`，因此 demo 直接调用 `safe::killer_crc32(&input)`、`safe::killer_verify(&input)`、`safe::killer_last_stats()`，**没有任何 `unsafe` 块**。`raw::` 模块和基于指针的 compress/uncompress 入口仍保留给高级调用者；demo 不再要求消费者手写 span 的 offset 或长度。

Lua 消费者加载生成的 LuaJIT 绑定模块（`gen/amc_lua_ffi.lua`），自己不再声明任何 C 类型：

```lua
local amc = dofile("gen/amc_lua_ffi.lua")
local lib = amc.load("libkiller.so")

local input = ffi.new("uint8_t[10]", 1, 2, 3, 4, 5, 6, 7, 8, 9, 10)
local crc = lib.killer_crc32(amc.span_u8(input, 10))
```

该模块包含 `ffi.cdef` 文本、加载时把 `ffi.sizeof`/`ffi.offsetof` 与 artifact 布局对比的校验、为每个 `abix_span_*` 记录生成的借用视图 helper，以及 `load(path)`——后者会拒绝缺少已声明符号的库。因此陈旧或被手改的 cdef 会在模块加载时失败，而不是在第一次调用时读错 offset。

本 demo 执行的是 **LuaJIT FFI** 投影。Aue 的 Lua 5.4 契约（`amc_lua_contract.hpp`）由同一个 artifact 生成，并对相同入口做检查，但这里不运行 Aue conformance 路径；见 [`Aue/README.md`](../../packages/aue/README.md)。

### 2. 字段宽度漂移是编译错误

`api_bad_layout.hpp` 把 `KillerStats::input_bytes` 改成 `uint64_t`。在 `amc_abi_check.hpp` 之前包含它，构建会因 size/offset/field width 不匹配失败。布局漂移在消费者重编译时被抓住，而不是上线后从错误 offset 读字段。

### 3. 函数签名漂移是 `amc diff` 错误

`api_bad_sig.hpp` 把 `killer_crc32` 返回值改为 `uint64_t`。构建第二个 artifact：

```bash
amc diff killer.abix killer_bad.abix
```

会报告 `function_signature_changed` 并返回非零。

### 4. 不匹配的 `.so` 在 `dlopen` 前被拒绝

Provider 内嵌生成的 ABIX Metadata Region。演示用：

```bash
amc metadata --from-elf --format json libkiller.so
```

读取两个 `.so` 的 `metadata_id`，加载器在身份与消费者编译时契约不一致时拒绝映射该库。这是 metadata identity 校验，**不是签名**，也不沙箱原生代码。见 [ABIX metadata](https://github.com/Sukanle/ABIX/blob/main/docs/abix/api_zh.md)。

这条门禁要求 provider 内嵌 AMC Metadata Region。第三方 `.so` 没有该 region 时没有身份可比，门禁不适用；[棕地 demo](brownfield-demo_zh.md) 不作此声明。

## 结果

```text
killer cpp: OK (...)
killer rust: OK (...)
killer zig: OK (...)
killer lua: OK (...)
field-width drift is rejected at compile time
FFI layout drift is rejected when the module loads
function signature drift is reported by amc diff
mismatched .so is rejected before dlopen
27 passed, 0 failed
```

缺少 `rustc` / `zig` / `luajit` 时对应消费者记为 SKIP；C++ 与失败演示仍会运行。

## 查看生成的包装代码

默认是 `<build>/tmp/killer-demo`（测试框架设置 `AMC_ARTIFACT_DIR` 时为 `AMC_ARTIFACT_DIR/killer-demo`）。可用 `KILLER_DEMO_DIR` 指定位置：

```bash
KILLER_DEMO_DIR=/tmp/killer-demo python3 packages/tests/python/killer/killer_demo_test.py target/*/bin/cli .
```

Rust consumer 改用 **共享 metadata crate**（`tools/skl-abix-metadata`）编译，这是既保持投影精简、又完整暴露 metadata 模块的生态路径。Demo 同时生成自包含和去 metadata 两种形式，便于对比隐形成本与精简绑定：

| 形式                    | 文件                            | 4 函数夹具             |
| ----------------------- | ------------------------------- | ---------------------- |
| 共享 crate（Demo 默认） | `gen/amc_generated.rs`          | 319 行 / 17,723 字节   |
| 自包含                  | `gen-embedded/amc_generated.rs` | 1,243 行 / 52,732 字节 |
| 无 metadata             | `gen-lite/amc_generated.rs`     | 114 行 / 4,624 字节    |

共享 crate 是本地 `publish = false` 实验。Demo 用 `cargo` 构建到 `cargo-target/`，再通过 `--extern` 把 rlib 传给 `rustc`。隐形成本就在这里：Cargo 项目必须依赖 `skl-abix-metadata`（目前是 path dependency），它不在 crates.io。只使用 `rustc`、或不想引入该依赖的仓库，应改用 `--rust-embedded-metadata`（自包含但重）或 `--rust-no-metadata`（最小、无运行时反射）。

要查看完整内嵌生成物，直接打开工作目录中的 `gen-embedded/amc_generated.rs`，或显式重新生成：

```bash
amc generate out/killer.abix -l rust --rust-embedded-metadata -o gen-embedded
```

目录中包含：

- `out/killer.abix` 及 `.meta`、`.semantic`、`.lowering`；
- `gen/amc_generated.hpp`、`amc_abi_check.hpp`、`amc_generated.rs`、`amc_generated.zig`、`amc_lua_contract.hpp`、`amc_lua_ffi.lua`；
- `gen-embedded/amc_generated.rs`，自包含 Rust 投影；
- `gen-lite/amc_generated.rs`，不含 metadata payload 的 Rust 投影；
- `cargo-target/`，Rust consumer 使用的 `skl-abix-metadata` 构建产物；
- provider `libkiller.so` 与四个 consumer 的二进制/源码；
- 签名漂移步骤生成的 `gen_bad/` 与 `libkiller_bad.so`；
- `bad_out/killer_bad.abix` 与 diff 夹具。

## 文件

| 文件                                               | 作用                          |
| -------------------------------------------------- | ----------------------------- |
| `packages/tests/python/killer/api.hpp`             | zlib 之上的公开 C ABI         |
| `packages/tests/python/killer/api.cpp`             | provider                      |
| `packages/tests/python/killer/api.abic.toml`       | AMC 契约                      |
| `packages/tests/python/killer/api_bad_sig.hpp`     | 签名漂移夹具                  |
| `packages/tests/python/killer/api_bad_layout.hpp`  | 字段宽度漂移夹具              |
| `packages/tests/python/killer/*_consumer.*`        | C++ / Rust / Zig / Lua 消费者 |
| `packages/tests/python/killer/killer_demo_test.py` | 编排与断言                    |
