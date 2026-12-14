# 路线与暂缓项

<p align="center">
  中文 · <a href="roadmap.md">English</a>
</p>

状态：持续更新的文档，最后更新于 2026-12-01。

## 当前阶段

AMC 处于快速迭代期。当前重点是 C++/Rust/Zig/Lua 前端、投影、artifact 与运行时的正确性和可用性。LLVM/Clang 是一等依赖，轻量化工具链不是当前产品的差异点。

## 暂缓：lite 工具链

**决策（2026-12-01）：当前迭代不实现 lite 系列工具，也不把它作为 P1 验收条件。**

lite 系列指：

- `amc-dump` 与两文件 `amc verify` 不链 LLVM；
- `amc generate -l rust|zig|lua` 及对应 provider 不链 LLVM；
- 可选的 `find_package(LLVM)` 构建档及其 CI 矩阵。

它**不**包括 `amc-cpp`、`amc coverage`，也不包括任何依赖 Clang AST、LLVM Object 或 DWARF 的路径；这些仍然保持 LLVM/Clang 工具。

### 为什么暂缓

- 命令、生成物、artifact 格式与 ABI 仍在快速变化，lite 路径需要持续追赶；
- 当前优先级是语义与生成正确性，不是最小依赖集合；
- 现阶段直接链 LLVM 可以接受：先把完整工具做对、做好用，再考虑做小。

### 需要什么

2026-12-01 调研记录的实现代价：

- 非 LLVM 文件 I/O 层（`amc-io-lite`），让 `libabix-format` 不再依赖 `llvm::MemoryBuffer` / `llvm::raw_fd_ostream` / `llvm::sys::fs`；
- ~~用更小的解析器替换 CLI 与语言 provider 里的 `llvm::cl`~~——已完成：`mcpplibs.cmdline` 0.5.0；
- 替换 Rust/Zig backend 和 `CodeIn` 里的 `llvm::raw_fd_ostream`；
- 拆分命令可执行文件，或新增独立的 `amc-verify` / `amc-dump` lite 二进制；当前单体 `amc` 还包含依赖 LLVM Object/DWARF/PDB 的 `coverage`；
- 把 `find_package(LLVM)` 改为可选，并处理安装 export、provider discovery 和 CI 矩阵；
- 从公共 `Query` / `Context` 头移除 `llvm::raw_ostream`，这是公共 C++ ABI/API 变更。

### 重新评估条件

满足任一条件时重新打开设计：

1. CLI、artifact/生成物格式和 ABI 至少跨一个 minor 稳定；
2. 出现明确的发行版、容器、air-gapped CI 或嵌入式 SDK 需求，要求 `dump` / `verify` 不安装 LLVM；
3. `libabix-format` / `libabix-abi` 需要作为无 LLVM 的独立 artifact 库交付；
4. lite 路径的维护成本低于它带来的发布与 CI 收益。

在此之前，roadmap 的 **5a（可复现构建）** 保持进行中，**5b（lite 工具链）** 保持暂缓。

## Validation 策略（v0.4.x -> v0.5.0）

- **v0.4.x**：`.abic.toml` 顶层 `validation = "none" | "boundary" | "debug"`（默认 `boundary`），记录在可选的 `VALIDATION` artifact section。C++ thunk 与 Zig slice helper 在边界校验 typed string view；`debug` 只在未定义 `NDEBUG` 时编译；Rust safe `&str` 入口始终校验。`amc diff`/`verify` 报告 `validation_changed`；`amc compatibility` 视为二进制兼容。
- **v0.5.0**：Zig frontend 与 RAII 投影对 borrowed/owned/optional/result 边界消费记录的策略，默认仍为 `boundary`，`debug` 受 Zig Debug 构建控制；`none` 只能显式启用，不能静默降级。

## 相关

- [平台支持](platform-support_zh.md)
- [C++ ABI 策略](cpp-abi-policy_zh.md)
- [Hostile 头文件语料](hostile-corpus_zh.md)
