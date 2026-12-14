# Zig 源码子集

<p align="center">
  中文 · <a href="subset.md">English</a>
</p>

`zig` frontend 是 **源码 ABI 读取器**，不是 Zig 编译器。它只解析可证明的 FFI 子集并写入 ABIX artifact；其余内容要么作为非 ABI 项目代码跳过，要么给出带 `file:line:column` 的诊断。本页是这一子集的版本化契约。

当前子集版本：**`zig-source-subset/1`**（AMC 0.5.0）。

## 声明

| Zig 声明                                     | Frontend 行为                                                 |
| -------------------------------------------- | ------------------------------------------------------------- |
| `pub const X = extern struct { ... };`       | ABI record；C 布局（字段、`align(N)`、嵌套类型）              |
| `pub const X = packed struct { ... };`       | ABI record；bit offset/width 与 packed backing size/alignment |
| `pub const X = extern union { ... };`        | ABI blob；C union size/alignment，模型中没有重叠字段          |
| `pub const X = packed union { ... };`        | ABI blob；所有字段必须具有同一 bit width                      |
| `pub const X = enum(T) { ... };`             | 带显式 tag type 的 ABI enum                                   |
| `pub const X = opaque {};`                   | ABI opaque handle；只能通过指针使用                           |
| `pub const X = <type>;`                      | ABI alias，带一个 `underlying` 字段                           |
| `extern fn name(...) callconv(.c) T;`        | ABI 函数声明                                                  |
| `export fn name(...) callconv(.c) T { ... }` | ABI 函数 + 导出符号                                           |

省略 `callconv` 的 `extern fn`/`export fn` 按 C 调用处理；其他调用约定一律拒绝。

## 类型

支持的 ABI 拼写：

- `bool`、`iN`/`uN`（8/16/32/64/128）、`f16`/`f32`/`f64`/`f128`；
- `c_char`、`c_schar`、`c_uchar`、`c_short`、`c_ushort`、`c_int`、`c_uint`、`c_long`、`c_ulong`、`c_longlong`、`c_ulonglong`、`isize`、`usize`；
- `*T`、`*const T`、`?*T`、`[*c]T`、`[*c]const T`、`[*]T`（后端统一为 `*const T` / `*mut T`）；
- `[N]T` 固定数组；
- listed files 中声明的 record、enum、alias、opaque 指针；
- 指针后端的 `anyopaque`。

`void` 与 `noreturn` 在 C ABI 没有值的位置可作为返回值/参数；它们不是值类型。

## 非 ABI 声明

以下内容属于普通项目代码，会被**跳过**且不进入 artifact：

- 普通 `fn`（未导出；ABI 入口是 `export fn`/`extern fn`）；
- 普通 `struct`（Zig-defined layout，记录为非 ABI 类型）；
- `test` 块、`comptime` 块、`usingnamespace`；
- 顶层 `var` / `threadlocal`；
- `const name = <value>;` 与 `const name = @import("...");`。

跳过不会隐藏已声明的符号。如果 `symbols` 指定了被跳过的声明，构建会以原因失败（例如 “a plain `struct` has Zig-defined layout”）；如果某个 ABI 类型或函数引用它，layout 会在引用位置失败。不存在猜测布局的降级路径。

## 拒绝的构造

以下构造会带源码位置 fail closed：

- tagged `union` 与 error union（`!T`）；
- 非指针 optional（`?T`）；
- slice（`[]T`、`[]const T`）与 sentinel-terminated 指针/slice；
- 函数指针与 `fn(...)` 字段；
- `comptime` 类型字段、`anytype`、泛型参数与未解析实例化；
- `allowzero`、`noalias`、`volatile`、address space 等改变 ABI 的指针限定；
- 隐式 tag 的 enum，以及没有显式 tag type 的 enum；
- 超过 255 bit 的 packed 字段（ABI field 模型无法编码）；
- 未知名称与按值递归类型。

## 显式 ABI 函数：`[[zig.expose]]`

函数可能由 `comptime`/`@export` 生成，或位于 frontend 未扫描的 `@import` 模块。此时显式写出具体 C 签名，而不是猜测：

```toml
[[zig.expose]]
function = "zig_handle_new"   # [[import]].symbols 使用的名字
symbol = "zig_handle_new"     # native symbol；默认等于 function
returns = "*Handle"           # ABI 拼写；默认 void
params = []                   # 按顺序的 ABI 拼写
```

规则：

- 每个拼写必须能在已解析的 layout/类型与 primitive 中解析；
- 函数名不能与源码中已解析的声明冲突；
- `[[zig.expose]]` 不解析、不执行 Zig 源码，因此它是显式契约而非推断；
- 仍需在 `[[import]].symbols` 中列出该函数。

## 多文件项目

`[[import]].files` 中的所有文件共享一个声明命名空间。AMC 不解析 import：另一个文件中的类型可按短名可见；未被列出的 `@import` 模块不能贡献类型。真实项目应列出包含 FFI 类型与函数的文件；内部模块可以不列，除非被列出的声明引用。

## 诊断

诊断形如 `file:line:column: message`，构建立即停止。某个声明失败时 frontend 不会写出部分 artifact。测试门禁：

- `amc-zig-frontend-test` — lexer/parser/layout/builder 单元；
- `amc-zig-source-test` — 源码到 `.abix` 与查询；
- `amc-zig-project-test` — 多文件项目、跳过策略、`[[zig.expose]]`；
- `amc-zig-source-interop-test` — 同一源码、同一 artifact、C++/Rust/Zig consumer；
- `amc-zig-oracle-test` — 与 `zigc @sizeOf`/`@alignOf`/`@offsetOf`/ `@bitOffsetOf` 对照。oracle 需要本机安装 `zig`；它只是测试门禁，`amc build` 从不调用 zigc。
