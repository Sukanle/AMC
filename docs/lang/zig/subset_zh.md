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

- 普通 `fn`（未导出；ABI 入口是 `export fn`/`extern fn`，除非被源内标注选中）；
- 普通 `struct`（Zig-defined layout，记录为非 ABI 类型；对其使用源内标注会 fail-closed，需改用 `extern struct` 或 `packed struct`）；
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

## 源内注释标注：`// @amc(expose)` 与 `// @abix(expose, name = "...")`

Zig 没有属性语法，因此 AMC 扫描紧挨声明上方的行注释：

```zig
// @amc(expose)
pub const Point = extern struct { x: i32, y: i32 };

// @amc(expose)
pub fn add(a: i32, b: i32) i32 { return a + b; }

// @amc(expose)
// @abix(expose, name = "zig_point_sum")
pub fn point_sum(point: Point) i32 { return point.x + point.y; }
```

- `// @amc(expose)` 自动选中声明（无需 `[[expose]].symbols` 或 `[[zig.bring]]` 条目）。`// @abix(expose)` 用于函数；`name = "<symbol>"` 覆盖由普通函数生成 wrapper 的 ABI 入口名（必须是合法 C 标识符）。
- 带标记的声明必须为 `pub`，以便生成的 bridge 引用。标记与声明之间允许空行与普通注释；字段/块内部、文件末尾的孤立标记、未知种类/参数、在类型或非普通函数上写 `name` 都会以 `file:line:column` 诊断 fail-closed。
- 带标记的 `extern struct` / `packed struct` / `extern union` / `packed union` / `enum(T)` / `opaque` / alias 会登记为 ABI 类型。带标记的普通 `struct` 会以 `file:line:column` 诊断 fail-closed：Zig 的自动布局没有保证的 C ABI 表示，编译器也禁止其出现在 `export fn` 中；应使用 `extern struct` 或 `packed struct`。
- 带标记的 `extern fn`、`export fn` 保留源码名字/符号并直接选中（不生成 wrapper）。带标记的普通 `pub fn` 是 Zig 内部函数，由 `generated/abix/bridge.zig` 生成 C ABI wrapper：默认 ABI 入口/符号名为 `abix_<name>`，可用 `// @abix(expose, name = "...")` 覆盖。
- 存在源内标记时，未标记声明不会导出，除非同时列入 `[[expose]].symbols`（两者合并）。源内标记覆盖同名 TOML `[[zig.bring]]` 条目，并作为 `[[source_origin]]` / `.abix.meta` 的 `[[config_source]]` 记录（类型 `table = "expose"`，函数 `table = "zig.bring"`）。

### 生成的 bridge 与 comptime 校验

带源内标记的 Zig 生产者会写出 `generated/abix/bridge.zig`（或显式 `[thunks].output` 路径），包含：

1. 为带标记的普通 `pub fn` 生成的 `export fn <symbol>(...) callconv(.c)` 转发 wrapper；
2. 集中式 comptime 注册表：由 `.abix` 生成的期望表（`amc_expected_types`、`amc_expected_functions`），以及通过 `@typeInfo`、`@sizeOf`、`@alignOf`、`@offsetOf` 与函数内省生成的反射表（`amcReflectType`、`amcCheckFields`、`amcReflectFunction`、`amcCheckFunction`）；
3. `comptime` 断言。若 Zig 实际布局/字段名/类型/偏移或函数签名与 `.abix` 不一致，编译会以 `AMC ... mismatch` 失败，而不是产出不安全的 bridge。

bridge 以 Zig 模块名导入源文件（`amc_src_N`，每个 import 上方有 `// source module amc_src_N = <file>` 注释）。由于 Zig 模块不能 `@import` 模块根目录之外的文件，AMC 同时生成 `generated/abix/build.zig` 构建辅助文件，负责创建 `amc_src_N` 模块并调用 `addImport` 绑定。用户只需在项目根 `build.zig` 中导入：

```zig
const std = @import("std");
const amc_bridge = @import("generated/abix/build.zig");

pub fn build(b: *std.Build) void {
    const target = b.standardTargetOptions(.{});
    const optimize = b.standardOptimizeOption(.{});
    const lib = amc_bridge.addLibrary(b, "zig_annotated", target, optimize);
    b.installArtifact(lib);
}
```

若 bridge 需要作为其他模块的依赖，可使用 `amc_bridge.addModule(b, target, optimize)`。辅助文件中的路径相对项目根目录，因此根 `build.zig` 应位于配置目录（即 `api.zig` 所在目录）。

### 契约注释标注

声明上方的 `// @abix(owned|contract|error|error-set|interface|implements, ...)` 注释标注使用与 C++/Rust 相同的参数名与校验：字符串、整数、布尔、字符串数组以及标量表数组（用于 `error-set` 的 `codes = [{ name = "...", value = 1, condition = "..." }]`）。它们写入共享 `.attrs.toml` sidecar（`[[owned]]`、`[[contract]]`、`[[error]]`、`[[error-set]]`、`[[interface]]`、`[[implements]]`），并走与 C++/Rust 相同的源优先合并、签名交叉校验与 `.abix.meta` provenance；源内标注覆盖同名 TOML 条目。普通函数契约的默认声明名是其 ABI wrapper 名（`abix_<name>` 或 `@abix(expose, name = ...)`），类型契约默认 `owned.type`/`interface.name`/`error-set.name` 为类型名。带契约标注的普通 `pub fn` 还必须带 `// @amc(expose)`，以便 bridge 生成 wrapper。未使用源内标注的声明仍可用 `.abic.toml` 表配置契约。

## 显式 ABI 函数：`[[zig.bring]]`

函数可能由 `comptime`/`@export` 生成，或位于 frontend 未扫描的 `@import` 模块。此时显式写出具体 C 签名，而不是猜测：

```toml
[[zig.bring]]
function = "zig_handle_new"   # [[expose]].symbols 使用的名字
symbol = "zig_handle_new"     # native symbol；默认等于 function
returns = "*Handle"           # ABI 拼写；默认 void
params = []                   # 按顺序的 ABI 拼写
```

规则：

- 每个拼写必须能在已解析的 layout/类型与 primitive 中解析；
- 函数名不能与源码中已解析的声明冲突；
- `[[zig.bring]]` 不解析、不执行 Zig 源码，因此它是显式契约而非推断；
- 仍需在 `[[expose]].symbols` 中列出该函数。

## 多文件项目

`[[expose]].files` 中的所有文件共享一个声明命名空间。AMC 不解析 import：另一个文件中的类型可按短名可见；未被列出的 `@import` 模块不能贡献类型。真实项目应列出包含 FFI 类型与函数的文件；内部模块可以不列，除非被列出的声明引用。

## 诊断

诊断形如 `file:line:column: message`，构建立即停止。某个声明失败时 frontend 不会写出部分 artifact。测试门禁：

- `amc-zig-frontend-test` — lexer/parser/layout/builder 单元；
- `amc-zig-source-test` — 源码到 `.abix` 与查询；
- `amc-zig-project-test` — 多文件项目、跳过策略、`[[zig.bring]]`；
- `amc-zig-source-interop-test` — 同一源码、同一 artifact、C++/Rust/Zig consumer；
- `amc-zig-oracle-test` — 与 `zigc @sizeOf`/`@alignOf`/`@offsetOf`/ `@bitOffsetOf` 对照。oracle 需要本机安装 `zig`；它只是测试门禁，`amc build` 从不调用 zigc。
