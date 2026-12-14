# skl.mplugin.amc — 把 AMC 接进 mcpp 构建流

<p align="center">
  <a href="README.md">English</a> · 中文
</p>

`skl.mplugin.amc` 是 [mcpp 构建插件](https://github.com/mcpplibs/mcpp-index/blob/main/docs/build-plugins.md)：它把 AMC 接口编译器放到 `mcpp build` 的构建图里。项目不需要第二份构建描述、不需要 shell 步骤，也不必手写 `.abic.toml`，就能从 C++ 公开头文件得到 ABIX 契约和跨语言投影。

```text
C++ 公开头文件  ──amc build──►  .abix  ──amc generate──►  C++ 一致性检查头
   （契约）                       │                          Rust 绑定
                                  │                          Zig 绑定
                                  └──amc verify──►           Lua / LuaJIT 绑定
                                     漂移即构建失败
```

按 mcpp 的三类工作划分，它是一个 **tool**：不编译 mcpp 不认识的翻译单元，也不参与链接。它把 `amc build`、`amc generate`、`amc verify` 声明成构建边，因此这些工作可以增量、并行、可归因，并且和其他步骤一样出现在 `build.ninja` 里。

## 快速开始

```toml
# mcpp.toml
[build-dependencies]
skl.mplugin.amc = { version = "0.7.0", host-module = true }
```

```cpp
// build.mcpp
import std;
import mcpp;
import skl.mplugin.amc;

int main() {
    skl::mplugin::amc::options o;
    o.input.files        = {"include/math_api.hpp"};
    o.input.symbols      = {"math::add", "math::Point"};
    o.input.include_dirs = {"include"};
    o.projections        = {{.language = "cpp"}, {.language = "rust"}};
    return skl::mplugin::amc::configure(o) ? 0 : 1;
}
```

```bash
AMC=/path/to/amc mcpp build
```

只有 `amc` 不在 `PATH` 上时才需要 `AMC`。查找顺序是 `options::tool` → `$AMC` → `PATH`。provider 需要和 `amc` 可执行文件放在同一目录（`mcpp-index` / `xim` 的安装布局就是这样）；放在别处时用 `options::providers` 或 `$AMC_PROVIDERS_FILE`。

托管模式生成的 manifest 写在 mcpp 的输出目录里，四种投影落在 `target/.build-mcpp/out/<配置>/<包>/amc/<artifact>/<语言>/`，不会污染源码树。

## 两种用法

### 托管模式（默认）

由 `options::input` 推导 `.abic.toml`：

- `files` 和 `symbols` 就是 AMC 的契约，含义完全一致；
- `triple` 默认取 mcpp 的目标三元组（`mcpp::target()`），交叉编译只写一次；
- `include_dirs` 变成 `-I`；`standard` 变成 `-std=`，除非 `flags` 里已经有一个；
- `output` 默认是 `<包名>.abix`。

`symbols` 是契约而不是过滤器：列出的声明找不到时 AMC 直接失败。这是有意的：改名就是契约变更，不能悄悄产出一个更小的 artifact。

manifest 本身也是一条构建边，用 `${mcpp.self} write` 生成。因此 `mcpp emit build-database` 可以在不运行 AMC、也不在配置阶段写文件的情况下完成规划。

### 完整 manifest 模式

需要 `[[owned]]`、`[[contract]]`、`[[error]]`、`[[expose]]`、`[[adapt]]` 等 AMC 配置能力时，保留真正的 `.abic.toml` 并告诉插件：

```cpp
skl::mplugin::amc::options o;
o.manifest    = "interfaces/math_api.abic.toml";
o.projections = {{.language = "rust"}, {.language = "zig"}};
return skl::mplugin::amc::configure(o) ? 0 : 1;
```

插件只读取构建图需要的字段——`[[import]].files`、`[[import]].flags`、`[[export]].output`——其余字段交给 AMC 自己的读取器，报错仍带文件和行号。

## 把 ABI 验证变成 check

冻结契约加上 `amc verify` 就是一条构建检查：

```cpp
o.verify          = "contract/math_api.abix";
o.verify_blocking = true;   // 编译等待判定
```

`amc verify` 在漂移时返回非零，因此头文件里插入一个字段会在 `verify` 边失败，而不是等到运行时。不设 `blocking` 时检查与编译并行，但漂移仍然会让构建失败。

## 选项

| 选项                                          | 含义                                                                      |
| --------------------------------------------- | ------------------------------------------------------------------------- |
| `tool`、`providers`                           | `amc` 可执行文件与 `AMC_PROVIDERS_FILE`；空 = `$AMC` / 工具旁边 / `PATH`  |
| `manifest`                                    | 完整 manifest 模式；设置后忽略 `input`                                    |
| `input.files`、`input.symbols`                | 托管模式的接口面（必填）                                                  |
| `input.language`                              | 前端，`cpp`（默认）或 `rust`                                              |
| `input.triple`                                | 空 = mcpp 目标三元组                                                      |
| `input.flags`、`input.include_dirs`           | 前端 flag；include 目录变成 `-I`                                          |
| `input.standard`                              | `-std=` 值（默认 `c++23`；`flags` 已有则跳过）                            |
| `package_name`、`package_version`、`artifact` | 托管 manifest 的包身份与导出名                                            |
| `build_dir`、`cache`、`cache_dir`             | `amc build` 输出目录与实例缓存                                            |
| `artifacts`                                   | 导出产物；覆盖完整 manifest 的 `[[export]].output`                        |
| `inputs`、`dependencies`、`args`              | 额外监视文件、`--deps`、原样 `amc build` 参数                             |
| `projections`                                 | `amc generate` 边：`language`、`artifact`、`directory`、`args`、`outputs` |
| `projection_dir`                              | 投影根目录；默认 `<out_dir>/amc/<artifact>/<语言>`                        |
| `verify`、`verify_blocking`                   | 冻结 `.abix` 的检查边                                                     |
| `scan_includes`                               | 递归监视 `#include`（默认 `true`）                                        |
| `environment`                                 | 所有边共用的额外环境变量                                                  |

`projection::outputs` 是逃生舱：插件不认识的语言或参数组合，由调用者声明输出名。已知输出：

| 语言   | 文件                                                                         |
| ------ | ---------------------------------------------------------------------------- |
| `cpp`  | `amc_generated.hpp`、`amc_abi_check.hpp`                                     |
| `rust` | `amc_generated.rs`                                                           |
| `zig`  | `amc_generated.zig`、`amc_signature_check.zig`、`build.zig`、`build.zig.zon` |
| `lua`  | `amc_lua_contract.hpp`；加 `--lua-ffi` 时是 `amc_lua_ffi.lua`                |

## plan / submit

`configure` 只是组合，不是唯一入口。需要修改构建边的调用者可以拿到 plan，改完再提交：

```cpp
std::string error;
auto plan = skl::mplugin::amc::make_plan(o, error);
if (!plan) { std::cerr << error << '\n'; return 1; }
for (auto &edge : plan->edges)
    edge.env.push_back({"MY_TOOLCHAIN", "..."});
skl::mplugin::amc::submit(*plan);
```

`make_plan` 只读已声明的输入，不写任何文件；`submit` 是唯一输出 `mcpp:action` 行的地方。

## 增量

- manifest、接口文件、调用者的 `inputs` 都是 `amc build` 边的输入。
- 插件从接口文件出发，沿 `-I` / `input.include_dirs` 扫描 `#include "…"` 和 `#include <…>`。传递头文件被改会重新生成 artifact；头文件由别的边生成时，可关闭 `scan_includes`。
- 每个投影是独立边，只消费 artifact；改 Rust 投影的参数不会重跑 Zig。
- `amc` 的实例缓存默认开启在 `<out_dir>/amc-cache`，可被多个 AMC 进程并发使用。
- artifact 路径来自 manifest 自己的 `output`；`.meta`、`.semantic`、`.lowering` 会一并产出，但只有 `.abix` 声明为图输出。

## 限制

- 接口面是 **头文件 / 源文件**，不是 C++ 命名模块。AMC 通过 Clang 解析，`.cppm` 模块接口还不在当前前端输入模型里。
- AMC 还没有 depfile，插件只能保守地扫描 include；生成或条件包含的头文件请写进 `options::inputs`。
- `amc verify` 只比较第一个 artifact。多导出的 manifest 需要按 artifact 分别规划。
- 插件不把投影部署到可执行文件旁边。需要随产物分发时，用 `make_plan` 返回的路径调用 `mcpp::deploy`。
- 工具和 provider 是运行时依赖，插件不打包 AMC。

## 目录

```text
plugins/mcpp/
├── mcpp.toml              包 skl.mplugin.amc（module = id）
├── src/amc.cppm           options、plan、submit、configure
└── tests/
    ├── run.py             端到端夹具（需要 AMC=… 和 mcpp）
    └── consumer/          一个普通 mcpp 项目，使用该插件
```

在本目录执行 `mcpp build` 可以单独构建插件。运行夹具：

```bash
AMC=/path/to/staged/amc python3 tests/run.py
```

## 发布到 mcpp-index

包遵循 `<owner>.mplugin.<name>` 的索引规则：

- 包 / 模块 / 命名空间分别是 `skl.mplugin.amc`、`skl.mplugin.amc`、`skl::mplugin::amc`；
- 它是通用工具，因此住在自己的仓库（本仓库），消费者只写一行 `[build-dependencies]`；
- descriptor 放在 `pkgs/mcpp/skl.mplugin.amc.lua`，由 `tests/mcpp/skl-amc/` 的消费者成员验证。

目前尚未发布：需要先给仓库打 tag 并添加 descriptor，`mcpp add --build skl.mplugin.amc` 才能解析到它。
