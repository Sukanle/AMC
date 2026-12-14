# 棕地 demo：一个不是你写的二进制

<p align="center">
  中文 · <a href="brownfield-demo.md">English</a>
</p>

这是 [killer demo](killer-demo_zh.md) 的对照面。killer demo 从 provider 源码出发；这个 demo 从一个已经交付的资产出发。整条链路里没有 `api.hpp`、没有 `api.cpp`、没有 shim、也没有 provider 构建：

```text
/usr/include/zlib.h ─┐
                     ├─ amc build ─→ zlib.abix ─┬─ C++ consumer   (系统 header + 生成的 static_assert)
system libz.so ──────┘                         ├─ Rust consumer  (生成的投影，无 header)
                                               ├─ Zig consumer   (生成的投影，无 header)
                                               └─ Lua consumer   (生成的 LuaJIT FFI，无 header)
```

从普通构建运行：

```bash
ctest --test-dir build -R amc-brownfield-demo-test --output-on-failure
```

或直接运行：

```bash
python3 packages/tests/python/brownfield/brownfield_demo_test.py target/*/bin/cli .
```

`BROWNFIELD_ZLIB_HEADER`、`BROWNFIELD_ZLIB_LIBRARY` 可覆盖查找结果；`BROWNFIELD_DEMO_DIR` 用于指定 workspace（运行后保留）。

## 两个阶段

**阶段 1 —— 生产侧输入。** 契约指向一个本仓库并不拥有的 header：

```toml
[[import]]
language = "cpp"
files = ["/usr/include/zlib.h"]
symbols = ["z_stream_s", "z_stream", "crc32", "compress2", "uncompress", "compressBound", "zlibVersion"]
```

```bash
amc build -c zlib.abic.toml -B out
```

**阶段 2 —— 消费侧输入。** 测试会删除生产侧配置，只消费 `out/zlib.abix` 和系统 `libz.so`。它会断言消费者 workspace 中不存在 `api.hpp`、不存在 `api.cpp`、也没有 `zlib.h` 的副本。C++ 消费者包含系统 `<zlib.h>`；Rust、Zig、Lua 什么都不包含。

## 演示内容

### 1. 契约来自一个你不拥有的 header/二进制组合

`zlib.h` 是真实的 C header，带 `ZEXTERN` / `ZEXPORT`（zlib-ng 写作 `Z_EXTERN` / `Z_EXPORT`）、`z_const`、`#ifdef`，以及一个含函数指针的 14 字段 `z_stream_s`。契约在没有 shim、没有 provider 构建的情况下记录了这个 14 字段 record、它的 `z_stream` typedef 别名，以及自由函数。

### 2. 生成的 C++ 校验针对的是*系统* header

在 `amc_abi_check.hpp` 之前包含 `<zlib.h>`，系统 header 的布局就变成了编译期断言：

```cpp
#include <zlib.h>
#include "amc_abi_check.hpp"
```

生成的头文件会断言 `sizeof(z_stream_s)`、对齐、全部 14 个字段偏移和字段宽度。对 `z_stream` 别名只断言 size 与对齐：别名就是目标类型本身，没有自己的成员。宿主机的 zlib 与契约不一致时，消费者构建直接失败。

### 3. 三种语言完全不需要 header

Rust、Zig、Lua 只使用生成的投影。Rust 和 Zig 源码里没有 `zlib.h`，也没有手写 `extern` 块；Lua 消费者从 `amc_lua_ffi.lua` 加载生成的 `ffi.cdef`、布局校验和符号列表。

### 4. 声明面与真实导出面做差集

```bash
amc coverage out/zlib.abix --binary /usr/lib/libz.so
```

在常见的 Linux zlib 上：

```text
functions: declared=5 binary=88 covered=5
undeclared functions (in binary, not in artifact):
  adler32
  ...
  deflate
  ...
result: drift
83 undeclared function(s)
```

每个已声明函数都能在二进制中观察到（`covered=5`），门禁返回 `1`，因为二进制比契约多导出了 83 个函数。这才是诚实的棕地结果：契约是声明出来的子集，门禁把差距显示出来，而不是假装 header 已经描述了一切。

## 对 stripped 二进制做布局核对

`--dwarf --layouts` 会把声明的 record 与二进制的 DWARF 比较。系统 `libz.so` 是 stripped 的，没有可比较的信息：

```bash
amc coverage out/zlib.abix --binary /usr/lib/libz.so --dwarf --layouts
```

```text
layouts: declared=2 compared=0 matched=0 mismatched=0 missing-debug=2
  (no DWARF type definitions observed; use a -g build)
```

完整报告里的 `drift` 来自函数导出面（83 个导出未声明）；布局部分是 `missing-debug=2`，而不是 `compatible`。厂商如果提供 `-g` 构建（或 PDB），才拿得到真正的检查；`amc-layout-coverage-test` 覆盖匹配 provider 与 header/二进制漂移。

## 它不证明什么

- **没有 metadata 身份门禁。** 系统 `libz.so` 不携带 AMC Metadata Region，`amc metadata --from-elf` 无法识别它，killer demo 里的“不匹配 `.so`”门禁在这里不适用；那条门禁要求 provider 由 AMC 生成 metadata。
- **没有 DWARF bootstrap。** header 仍然存在。一个被 strip、且没有 header 的 `.so` 是另一个问题：`amc coverage --dwarf` 可以枚举带 linkage name 的函数，但还没有 `amc import --from-dwarf` / `--emit-abic`。
- **仅 Linux/ELF。** fixture 在其他平台跳过。契约路径本身与平台无关；查找逻辑和系统库不是。

## 文件

| 文件                                                       | 作用                                   |
| ---------------------------------------------------------- | -------------------------------------- |
| `packages/tests/python/brownfield/zlib.abic.toml`          | 契约模板；测试会重写 header 路径       |
| `packages/tests/python/brownfield/cpp_consumer.cpp`        | C++ 消费者：系统 `<zlib.h>` + 生成校验 |
| `packages/tests/python/brownfield/rust_consumer.rs`        | Rust 消费者：仅生成的投影              |
| `packages/tests/python/brownfield/zig_consumer.zig`        | Zig 消费者：仅生成的投影               |
| `packages/tests/python/brownfield/lua_consumer.lua`        | LuaJIT 消费者：仅生成的 FFI 模块       |
| `packages/tests/python/brownfield/brownfield_demo_test.py` | 两阶段编排与 coverage 断言             |

## 与 killer demo 的关系

| Demo                             | 输入                                 | 证明                                                     |
| -------------------------------- | ------------------------------------ | -------------------------------------------------------- |
| [killer demo](killer-demo_zh.md) | provider 源码（`api.hpp`/`api.cpp`） | 一份源码契约 fan-out 到四种语言；布局/签名/metadata 门禁 |
| 棕地 demo                        | 系统 header + 系统二进制             | 契约可以建立在一个本仓库没有源码的资产上                 |

两者走同一条 `amc build` → `.abix` → `amc generate` 路径。区别在于契约事实的来源。
