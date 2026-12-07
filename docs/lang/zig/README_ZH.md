# Zig

<p align="center">
  <a href="README.md">English</a> · 中文
</p>

Zig 既是 ABIX 目标语言，也是实验性源码语言：AMC 可以把已有 `.abix` 投影成 Zig，也可以通过 `zig` 前端把一个小型 FFI 子集解析成 ABIX IR。

> **状态：实验性。** Zig 源码前端目前覆盖 `extern struct`、`opaque`、`enum`、alias、`extern fn` 与 `export fn`；支持 `packed struct` bit 布局、packed union 与 extern union；tagged union 会被拒绝。非 ABI 项目代码（普通 `fn`/`struct`、`test`、`comptime`、全局变量、`@import`）会被跳过而不是猜测；`[[zig.expose]]` 用于显式声明 `comptime @export` 或导入模块符号的具体 ABI。泛型与 `anytype` 会被拒绝。生成的 `build.zig`/`build.zig.zon` 只暴露 module，不负责链接 provider。`[[owned]]` handle 与 ABIX owner / owned-view 类型会生成 RAII 包装，extern 显式声明 `callconv(.c)`，并可选用 `amc_signature_check.zig` 断言函数签名。生成的命名与结构可能变化。

## 你会得到什么

- 布局兼容的 `extern struct` 记录。
- 导出符号的 `extern fn` 声明，并显式使用 `callconv(.c)`。
- `[*c]` 类型指针与 opaque handle；C 指针拼写在调用点内联，不再生成 `@"..."` 别名。
- `[[owned]]` handle 的 `OwnerOf<Type>` RAII（`create` / `from_raw` / `destroy` / `deinit` / `as_ptr`）。
- ABIX owner handle 的 `OwnerOf<T>` RAII，以及 owned view 的 `OwnedString*` / `OwnedText*` / `OwnedSpan*` RAII（`from_raw` / `view` / `slice` 或 `items` / `deinit` / `into_raw`）。
- `comptime` 的 size / align / offset / enum tag 断言，以及可选的函数签名与调用约定检查模块。
- 可选的 `amc-zig-helper`：host-only `@typeInfo` probe，输出 `amc.zig.semantic/1` 布局/签名事实。

## 角色

- `amc --describe-language zig` 报告 `frontend backend protocol=jsonl-v1`。
- `amc-zig` 是独立的 provider 进程；它消费与 Rust、C++ 后端相同的 ABIX IR。
- Zig 源码 import 使用 `[[import]] language = "zig"`；同一个 artifact 之后可以驱动 `amc generate -l cpp|rust|zig`。

## Zig 源码 import

```toml
[[import]]
language = "zig"
files = ["api.zig"]
symbols = ["Point", "add"]
```

```bash
amc build -c api.abic.toml -B build/
```

parser 能发现 `extern struct`、`opaque`、`enum`、alias、`extern fn` 与 `export fn`；layout 引擎计算 primitive、pointer、array、extern struct、packed struct/union 与 extern union 的 C ABI size/align/offset。`packed struct` 字段记录为 bitfield，并由各 backend 投影为精确字节 blob；packed/extern union 保留 size/align 并投影为 blob。非 ABI 项目声明（普通 `fn`/`struct`、`test`、`comptime`、全局变量、`@import`）会被跳过且不进入导出面；被 `symbols` 选中或被引用的非 ABI 声明仍会带原因失败。tagged union、泛型、`anytype`、slice 与 optional value 仍 fail closed。`[[zig.expose]]` 为 `comptime @export` 或导入模块符号记录显式 C 签名。完整契约见[源码子集](subset_zh.md)。

## 生成的投影

```bash
amc generate build/package.abix -l zig -o gen/
```

`amc_generated.zig` 包含：

- 布局兼容记录的 `extern struct` 声明；
- 导出函数的 `extern fn` 声明，带 `callconv(.c)`；
- `[*c]` 带类型指针；不透明 pointee 使用可空指针；
- `[[owned]]` handle 的 `OwnerOf<Type>` 包装、ABIX owner handle 的 `OwnerOf<T>` 包装，以及 owned view 的 `OwnedString*` / `OwnedText*` / `OwnedSpan*` 包装；
- 类型身份、大小、对齐与字段 offset 的 `ABIX_*` 常量；
- 带 `@sizeOf`、`@alignOf` 与 `@offsetOf` 断言的 `comptime` 块；
- 可选的 `amc_signature_check.zig` 函数签名与 `callconv(.c)` 断言；
- 生成的 `build.zig` / `build.zig.zon`：`amc_abi` module 与 `zig build check`。

驱动 Rust 投影的同一份 artifact 也驱动 Zig 投影。`tests/interop/` 会构建同一个原生库，并让两个消费者都对它运行；AMC 中没有加入任何 Zig 专属信息。

## 下一步

- [源码子集契约](subset_zh.md)
- [快速开始](quickstart_zh.md)
- [高级特性：布局检查与限制](advanced_zh.md)
- [用户迁移成本预览](../migration_zh.md)
