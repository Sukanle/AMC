# Zig 高级特性

<p align="center">
  <a href="advanced.md">English</a> · 中文
</p>

布局校验、跨语言互操作与当前限制。

> **状态：实验性（backend-only）。** Zig 投影还不是完整的工具链集成：没有 Zig 前端、没有 `build.zig`/`build.zig.zon` 辅助，也还没有 `[[owned]]` RAII 包装。完整的 Zig AST/工具链支持推迟到 v0.5.0 之后。

## 布局检查

`comptime` 块会把布局不匹配变成构建失败：

```zig
comptime {
    if (@sizeOf(DemoVec2) != 16) @compileError("DemoVec2 size mismatch");
    if (@alignOf(DemoVec2) != 8) @compileError("DemoVec2 align mismatch");
    if (@offsetOf(DemoVec2, "y") != 8) @compileError("DemoVec2::y offset mismatch");
}
```

这是 C++ `static_assert` 与 Rust `const assert!` 在 Zig 中的对应物：记录的 ABI 在编译期被验证，原生调用还来不及出错。

## 跨语言互操作

驱动 Rust 投影的同一个 artifact 也驱动 Zig 投影。`tests/interop/` 构建一个原生库，并让两种消费者都对它运行；AMC 中没有加入 Zig 专属信息。

## 限制与说明

- 目前 Zig 是实验性且 backend-only：没有 Zig 源码提取器，因此 Zig provider 必须通过其他前端或生成的 artifact 暴露 ABI 兼容边界。
- `[[owned]]` 类型只投影为裸 `extern fn` 的 create/destroy 对；还没有生成的 owner 包装或 `deinit` 生命周期。`[[expose]]` handle 会得到 `*Handle`，但不覆盖 `[[owned]]`。
- 没有 `build.zig` / `build.zig.zon` 集成：消费方需手动把 `amc_generated.zig` 加入模块并链接 provider。
- 生成面在单个文件内使用扁平命名（`Widget_ABIX_TYPE_ID_LO`、`ShapeProxy`、`@"struct S*"`）。Zig 的 `@import` 已经为每个生成文件提供独立 namespace，按 `const a = @import("a.zig"); const b = @import("b.zig");` 导入即可；不要把两个投影 `usingnamespace` 到同一作用域。v0.5.x 清理前，这些扁平命名应视为不稳定。
- C++ 重载会投影为不同条目：源码名重复时使用稳定的 `name_<identity>` 别名，`extern fn` 使用记录的 mangled symbol。
- 导出面仍必须能用原生 ABI 表达；Zig 内部类型与 allocator 留在模块内部。
- 记录的 ABI 是 target 相关的；Zig 消费方必须按与 provider 相同的 target 与 C ABI 构建。
- `[*c]` 指针保留 C 指针语义，`extern struct` 与 `comptime` 检查则把布局钉死。
- 错误边界投影为生成的 tagged union `AmcResult(T, E)`，不是 Zig `error{}` / error-set union；原生 Zig 错误映射延后。
- ABIX IR 中没有加入任何 Zig 专属概念；投影完全由 artifact 推导。
