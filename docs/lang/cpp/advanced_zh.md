# C++ 高级特性

<p align="center">
  <a href="advanced.md">English</a> · 中文
</p>

投影细节、header-only 接口层与实现布局。

## 接口层

C++ 接口层是 header-only 的，位于 [`SKL/ABIX/Interface/`](https://github.com/Sukanle/ABIX/tree/main/include/SKL/ABIX/Interface)：

- `Contract.h`：`InterfaceId`、`method_signature`、`interface_id`、`InterfaceMethod` 与 `InterfaceImplementation`。
- `Proxy.h`：`UniqueInterfaceProxy<Traits>`；生成或手写的代理提供 `shape.area()`。
- `Catalog.h` / `Ref.h`：进程内注册与一次性解析。
- `Module.h` / `ModuleCatalog.h` / `Lease.h` / `Discovery.h`：动态 module manifest 与租约。
- `Owner.h` / `CABI/OwnerLease.h`：跨模块所有权与 canonical owner/lease C ABI。
- `Declaration.h`：声明糖（`SKL_ABIX_INTERFACE_DECLARE`）与版本打包辅助宏。

provider 保留自己的 class、虚函数与布局。适配器是唯一的桥；接口从不参与 `TypeID` / `LayoutHash` / `ABIHash`。

## 实现布局

provider 按职责拆分，避免 Clang 前端和 emitter 后端重新变成单文件：

| 路径                                                  | 职责                                            |
| ----------------------------------------------------- | ----------------------------------------------- |
| `packages/frontend/modules/frontend_cpp_cpp_api.cppm` | 公共前端入口（`run_frontend`）                  |
| `packages/backend/modules/backend_cpp_cpp_api.cppm`   | 公共后端入口（`run_backend`）                   |
| `packages/impl/modules/`                              | `Native`、`Extractor`、`ThunkEmitter` 声明      |
| `packages/impl/src/`                                  | Clang visitor 与 thunk 实现                     |
| `packages/impl/modules/`                              | emitter 声明                                    |
| `packages/impl/src/`                                  | projection/interface/handle/error/check emitter |
| `CodeIn/Cpp/Prologue.hpp`                             | 运行时加载的生成 prologue                       |

`Extractor` 是不持有资源的 Clang visitor；`ThunkEmitter` 是不持有资源的操作类。 C++ backend 入口只负责加载 artifact、应用 lowering 并调用 emitter。私有头文件只有在 `-DAMC_INSTALL_PRIVATE_HEADERS=ON` 时才会安装。

## 生成的投影细节

```bash
amc generate build/package.abix -l cpp -o gen/
```

`amc_generated.hpp` 包含布局兼容的 C++ 类型与 typedef、ABI 常量、所有权与错误边界 helper，以及 metadata region 访问器。对接口契约，它还会生成 `k<Name>Interface`、`k<Name>Version`、`<Name>_<method>_fn` typedef、一个带类型化零基 `Slots` 表与期望签名的 `Traits` struct，以及当每个方法首参都是对象句柄时的 `UniqueInterfaceProxy` 派生代理。

每份投影都位于 `skl::amc::generated::<package>` 下，`<package>` 是 `.abic.toml` 中 `[package].name` 的安全化拼写。该 package namespace 是 `inline`：单个 artifact 仍可使用历史的 `skl::amc::generated::Foo` 拼写；两个都定义 `Foo` 的 artifact 可以在同一个翻译单元中包含：

```cpp
#include "a/amc_generated.hpp"   // skl::amc::generated::pkg_a::Foo_ABIX
#include "b/amc_generated.hpp"   // skl::amc::generated::pkg_b::Foo_ABIX
static_assert(skl::amc::generated::pkg_a::Foo_ABIX::size == 16);
```

生成的 Lua/Aue contract 头也使用同一个 package namespace。

`amc_abi_check.hpp` 是编译期布局检查。请把它放在它所引用的原生声明之后：

```cpp
#include "demo_api.hpp"
#include "amc_abi_check.hpp"
```

它断言 `sizeof`、`alignof`、逐字段 `offsetof` 与逐字段宽度。位域与隐式命名的类型会被跳过，因为 `offsetof` / `sizeof` 对它们没有定义。非 standard-layout 记录，或包含 private/protected 非静态成员的记录，只保留 `sizeof`/`alignof` 断言：这类类型的 `offsetof` 只是 conditionally-supported，且成员名在当前上下文中不可访问。

## C++ 重载

`symbols` 选择的是源码实体，而不是单个 ABI 条目：列出 `f` 会导入 `f` 的所有重载。每个条目保留源码名用于诊断，同时单独记录 Clang 的 mangled linker symbol。这覆盖普通重载（`f(int)` 与 `f(double)`）以及 call-shape 变体（`f(int)` 与 `f(int, ...)`、不同调用约定或 `this`）。

Rust 与 Zig 投影在名字唯一时使用逻辑名，重名时使用稳定的 `name_<identity>` 形式，并通过记录的 symbol 绑定原始入口（Rust 的 `#[link_name = "..."]`、Zig 的 `extern fn` symbol）。C++ 投影直接使用原生声明。逻辑 `signature` 仍是 ABIX 兼容的 method signature；call-shape 变体由 `function_identity` 与 call-ABI record 承载。

## 限制与说明

- C++ STL 类型不能原样跨越边界；需要声明 `[[view]]`、`[[instantiate]]` 或 `[[expose]]` 映射，或使用 ABIX-STD 契约。
- 记录的 ABI 是 target 相关的。两端应使用相同的 target、编译器 ABI 与调用约定。
- 接口层不要求继承或虚函数；普通 `struct` 即可。
- 生成的 C++ header 面向 C++17。
- Clang 前端需要 LLVM / Clang 开发库；Rust 与 Zig provider 不需要。
- 重载集只有在每个条目都有不同的 linker symbol 时才可投影。C++ 前端会记录 mangled symbol；手写 artifact 必须设置 `Function::symbol`，不能依赖源码名。
