# Zig 高级特性

<p align="center">
  <a href="advanced.md">English</a> · 中文
</p>

布局校验、跨语言互操作与当前限制。

> **状态：实验性。** Zig 投影还不是完整的工具链集成：Zig 源码前端只覆盖 FFI 子集；packed struct 以 bitfield blob 表示，tagged union 会被拒绝，非 ABI 项目声明会被跳过。`[[owned]]` handle 与 ABIX owner / owned-view 类型会生成 RAII 包装，并可选生成函数签名检查模块。`[[zig.expose]]` 可为 `comptime @export` 或导入模块符号声明具体 C 签名。完整的 Zig AST/工具链支持推迟到 v0.5.0 之后。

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

枚举投影为其底层整数；`comptime` 块会断言 size、align 与 tag 位宽（`@typeInfo(E).int.bits`）。alias 与 array 断言 size/align。bitfield、union 与 packed 记录投影为精确的字节 blob，因此只断言 size/align，不声称字段 offset。

投影还记录 artifact 的 `pointer_bits` / `endianness` 并生成 comptime guard：消费者目标的数据模型与 artifact 不一致时直接编译失败。

## Ownership RAII

三类相关包装由 lowering 记录生成：

- `[[owned]]` 记录（factory + release 入口）生成 `OwnerOf<Type>`，提供 `create` / `from_raw` / `destroy` / `deinit` / `as_ptr`。
- ABIX owner handle（`abix_owner_<T>`）生成 `OwnerOf<T>`，提供 `from_raw` / `object` / `module_instance` / `deinit` / `into_raw`。
- ABIX owned view（`abix_owned_str*`、`abix_owned_text_<enc>`、`abix_owned_span_<T>`）生成 `OwnedString*` / `OwnedText*` / `OwnedSpan*`，提供 `from_raw` / `view` / `slice`（字符串 code unit）或 `items` / `len` / `module_instance` / `deinit` / `into_raw`。

```zig
var owner = abi.OwnerOfWidget.create(7) orelse return error.CreateFailed;
defer owner.deinit();

var text = abi.OwnedString8.from_raw(abi.demo_owned_str8(7)) orelse
    return error.InvalidOwner;
defer text.deinit();
_ = text.slice();
```

`from_raw` 校验 ABIX owner envelope：`flags == 0`、`mode` 为 owned 或 copied、`object != null`、`destroy != null`。包装通过 `owner.destroy(owner.object)` 恰好释放一次。Zig 没有 move-only 类型，因此按约定视为 move-only：`deinit` 与 `into_raw` 会清空 owner，使重复 `deinit` 成为 no-op；但在释放前复制出的副本仍会别名同一块分配。

## 函数签名检查

`amc generate -l zig` 还会写出 `amc_signature_check.zig`。在链接完整原生库时导入它：

```zig
comptime {
    _ = @import("amc_signature_check.zig");
}
```

它用 `@typeInfo(@TypeOf(...)).@"fn"` 断言每个自由 extern 函数的返回类型、参数个数和参数类型。它单独成文件，避免只链接投影子集的消费者被迫解析全部 extern 符号。`extern fn` 声明本身已经带 `callconv(.c)`。

## 可选 Zig helper

`amc-zig-helper` 是 `amc-rustc-helper` 的 Zig 对应物：它编译一个临时的 `@typeInfo` probe，导入源模块并输出 `amc.zig.semantic/1` 布局/签名文档。

```bash
amc-zig-helper --source api.zig --output api.json \
  --types Point,Color --functions add --opaque-types OpaqueHandle
```

源码 parser 仍是默认发现路径。helper 只在 host 上运行；跨 target 布局由 parser + `[[import]].triple` 提供。`extern fn` 声明需要 `--library` / `--library-path`，或者必须在被导入模块内定义。见 [`tools/zig-helper/README.md`](../../../tools/zig-helper/README.md)。

## 跨语言互操作

驱动 Rust 投影的同一个 artifact 也驱动 Zig 投影。`tests/interop/` 构建一个原生库，并让两种消费者都对它运行；AMC 中没有加入 Zig 专属信息。

## 限制与说明

- 目前 Zig 是实验性：源码前端覆盖 FFI 子集（`extern struct`、`packed struct/union`、`extern union`、`extern fn`/`export fn`），非 ABI 项目声明会被跳过；tagged union、泛型与 `anytype` 不在 ABI 子集内。`[[zig.expose]]` 为源码不可见的符号声明显式 C 签名。
- `[[owned]]` 类型生成 `OwnerOf<Type>`；`[[expose]]` handle 生成 `*Handle`；ABIX owner handle 与 owned string/span view 生成上文所述的包装。
- 不再缺少 `build.zig` / `build.zig.zon`：`amc generate -l zig` 会在投影目录生成它们。`build.zig` 暴露 `amc_abi` module 与 `zig build check`（编译投影和签名检查），但不接管用户构建、也不链接 provider。AMC 不会覆盖不是自己生成的 `build.zig`，此时生成内容写到 `amc_build.zig`。
- 生成面在单个文件内使用扁平命名（`Widget_ABIX_TYPE_ID_LO`、`ShapeProxy`）。`void*`、`int (void *, int)*` 等 C 指针拼写在调用点内联，不再生成 `@"..."` 别名。Zig 的 `@import` 已经为每个生成文件提供独立 namespace，按 `const a = @import("a.zig"); const b = @import("b.zig");` 导入即可；不要把两个投影 `usingnamespace` 到同一作用域。v0.5.x 清理前，这些扁平命名应视为不稳定。
- C++ 重载会投影为不同条目：源码名重复时使用稳定的 `name_<identity>` 别名，`extern fn` 使用记录的 mangled symbol。
- 导出面仍必须能用原生 ABI 表达；Zig 内部类型与 allocator 留在模块内部。
- 记录的 ABI 是 target 相关的；Zig 消费方必须按与 provider 相同的 target 与 C ABI 构建。
- `[*c]` 指针保留 C 指针语义，`extern struct` 与 `comptime` 检查则把布局钉死。
- 错误边界投影为生成的 tagged union `AmcResult(T, E)`，不是 Zig `error{}` / error-set union；原生 Zig 错误映射延后。
- ABIX IR 中没有加入任何 Zig 专属概念；投影完全由 artifact 推导。
