# Killer demo：zlib 跨四种语言

<p align="center">
  中文 · <a href="killer-demo.md">English</a>
</p>

一个真实库、一个 `.abix` artifact、四个消费者，外加三种失败演示：

```text
C++ provider (zlib)
      │  amc build
      ▼
  killer.abix
  ├── C++ consumer   (amc generate -l cpp + 生成的 static_assert)
  ├── Rust consumer  (amc generate -l rust)
  ├── Zig consumer   (amc generate -l zig)
  └── Lua consumer   (amc generate -l lua + LuaJIT FFI)
```

从普通构建运行：

```bash
ctest --test-dir build -R amc-killer-demo-test --output-on-failure
```

或直接运行：

```bash
python3 tests/killer/killer_demo_test.py build/Release/bin .
```

## 演示内容

### 1. 一个契约，四个消费者

Provider 是 zlib 之上的薄 C ABI：

```c
struct KillerStats { uint32_t input_bytes; uint32_t output_bytes; uint64_t checksum; };
uint32_t killer_crc32(const uint8_t *data, uint64_t length);
int32_t  killer_compress(...);
int32_t  killer_uncompress(...);
KillerStats killer_last_stats(void);
```

C++、Rust、Zig、Lua 四个消费者对同一段 10 字节数据做压缩/解压，并检查 `KillerStats`。C++ 消费者包含生成的 `amc_abi_check.hpp`，`static_assert` 在 `main` 之前运行。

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

## 结果

```text
killer cpp: OK (...)
killer rust: OK (...)
killer zig: OK (...)
killer lua: OK (...)
field-width drift is rejected at compile time
function signature drift is reported by amc diff
mismatched .so is rejected before dlopen
20 passed, 0 failed
```

缺少 `rustc` / `zig` / `luajit` 时对应消费者记为 SKIP；C++ 与失败演示仍会运行。

## 查看生成的包装代码

默认是 `<build>/tmp/killer-demo`（测试框架设置 `AMC_ARTIFACT_DIR` 时为 `AMC_ARTIFACT_DIR/killer-demo`）。可用 `KILLER_DEMO_DIR` 指定位置：

```bash
KILLER_DEMO_DIR=/tmp/killer-demo python3 tests/killer/killer_demo_test.py build/Release/bin .
```

目录中包含：

- `out/killer.abix` 及 `.meta`、`.semantic`、`.lowering`；
- `gen/amc_generated.hpp`、`amc_abi_check.hpp`、`amc_generated.rs`、`amc_generated.zig`、`amc_lua_contract.hpp`；
- provider `libkiller.so` 与四个 consumer 的二进制/源码；
- 签名漂移步骤生成的 `gen_bad/` 与 `libkiller_bad.so`；
- `bad_out/killer_bad.abix` 与 diff 夹具。

## 文件

| 文件                               | 作用                          |
| ---------------------------------- | ----------------------------- |
| `tests/killer/api.hpp`             | zlib 之上的公开 C ABI         |
| `tests/killer/api.cpp`             | provider                      |
| `tests/killer/api.abic.toml`       | AMC 契约                      |
| `tests/killer/api_bad_sig.hpp`     | 签名漂移夹具                  |
| `tests/killer/api_bad_layout.hpp`  | 字段宽度漂移夹具              |
| `tests/killer/*_consumer.*`        | C++ / Rust / Zig / Lua 消费者 |
| `tests/killer/killer_demo_test.py` | 编排与断言                    |
