# .abic — ABI Configuration

<p align="center">
  中文 · <a href="abic.md">English</a>
</p>

<details>

<summary>目录</summary>

- [定位](#定位)
- [核心职责](#核心职责)
- [格式：TOML](#格式toml)
- [完整示例](#完整示例)
- [配置节详解](#配置节详解)
- [运行模式](#运行模式)
- [与 .abix 的关系](#与-abix-的关系)
- [最小示例](#最小示例)
- [设计原则](#设计原则)

</details>

## 定位

`.abic` 是**声明式 ABI 配置文件**，描述"如何构建 ABI"的意图与策略，而非 ABI 事实本身。

```
.abic = Intent / Policy
.abix = Fact / Artifact
```

`.abic` 更接近 CMakeLists.txt / Cargo.toml / protobuf options / compiler configuration，而不是最终 ABI 数据库。

## 核心职责

| 职责         | 配置节                      | 说明                                                      |
| ------------ | --------------------------- | --------------------------------------------------------- |
| 声明源       | `[[expose]]`                | 语言与要扫描的文件，以及可选 flags / compilation database |
| 声明导出范围 | `[[expose]].symbols`        | 哪些类型、函数构成导出的 ABI 表面                         |
| 声明输出     | `[[expose]].output`         | `.abix` 产物写到哪里                                      |
| 声明所有权   | `[[owned]]`、`[[contract]]` | 释放策略与逐交互所有权模式                                |
| 声明错误边界 | `[[error]]`                 | 函数在哪里报告状态、结果放在哪里                          |
| 声明目标平台 | `[target]`                  | 用于验证的目标平台事实                                    |

## 格式：TOML

`.abic` 面向**人**，因此使用 TOML 这种可读的格式。

## 完整示例

```toml
[package]
name = "mylib"
version = "2.0"

[[expose]]
output = "build/mylib.abix"
language = "cpp"                       # cpp | rust（前端）；lua/zig 仅用于 generate
triple = "x86_64-pc-windows-msvc"       # 编译器 target；"host" = 工具链默认
flags = ["-std=c++17"]
# compile_commands = "compile_commands.json"   # 可选，存在时替代 flags
files = ["src/foo.hpp", "src/bar.hpp"]
symbols = ["Foo", "Bar", "FooKind", "foo_create", "foo_destroy", "bar_process"]

# 释放策略：被拥有的值如何创建与释放
[[owned]]
type = "Foo"
create = "foo_create"
destroy = "foo_destroy"

# 逐交互所有权模式（borrowed / owned / copy）
[[contract]]
function = "foo_create"
returns = "owned"
release = "foo_destroy"

[[contract]]
function = "bar_process"
params = ["borrowed"]

# 错误边界：状态在返回值，结果通过参数 2
[[error]]
function = "bar_process"
domain = "0x1003000000000001"
condition = "invalid_argument"
success = 0
value = 2

# 泛型实例化：前端实例化模板，AMC 记录具体实体 `abix_span_i32`
[[instantiate]]
template = "abix_std::abix_span"
args = ["int32_t"]
as = "abix_span_i32"

# 可选的目标断言；target 本身来自 [[expose]].triple。
[target]
pointer_bits = 64
c_long_bits = 32

```

## 配置节详解

### 全局：`validation`

```toml
validation = "boundary"   # none | boundary | debug
```

`validation` 是生成代码的全局运行期边界策略，记录在 `.abix` artifact 的可选 `VALIDATION` section 中，因此 `amc generate` 会沿用 `amc build` 的策略。它是代码生成策略，不是 ABI 事实：不进入 `TypeID`、`LayoutHash`、`CALL_ABI` 或 `ABIHash`。

| 值         | 生成行为                                                                                                                                  |
| ---------- | ----------------------------------------------------------------------------------------------------------------------------------------- |
| `none`     | 不生成边界检查。仅用于完全可信的热路径。                                                                                                  |
| `boundary` | 每个生成的边界入口校验 typed string view（编码已知、与类型级标签一致、flags 合法、空值规范）。违反时中止调用路径。默认值：wire 可以撒谎。 |
| `debug`    | 同样的检查只在未定义 `NDEBUG` 时编译。                                                                                                    |

该策略作用于生成的 C++ thunk 与 Zig slice/accessor helper。Rust safe facade 无论策略如何都校验 `&str`；`none` 不会把带检查的 `&str` 变成未检查的字节。typed string view 的 `encoding`/`flags` 仍是 wire 值：`validation` 决定生成代码是否检查它，而不是决定契约是否存在。

### `[package]`

| 字段      | 类型   | 说明                                  |
| --------- | ------ | ------------------------------------- |
| `name`    | string | 包名（记入产物与 metadata region）    |
| `version` | string | 版本字符串（与 `.abix` 格式版本无关） |

带 `[plugin]` 时 `version` 必须是严格的 `major.minor.patch` 三元组：ABIX 用 `abix_semver` 编码，没有预发布 / build metadata 字段。叶子产物保留原来的自由格式。

### `[plugin]` — 模块分发策略

`[plugin]` 描述模块如何分发与加载。它是策略而不是 ABI 事实：不进入 `TypeID`、`LayoutHash`、`CALL_ABI` 或 `ABIHash`。策略保存在 `.abix` 镜像的可选 `PLUGIN_POLICY` section 中，并镜像到 `<artifact>.meta`；该 section 不标记为 required，因此早于它的 reader 会直接跳过。`amc build` 两者都写；`amc plugin manifest` 先读 section，读不到才回退 sidecar。没有 `[plugin]` 的模块是合法的叶子模块。

```toml
[plugin]
tier = "t3"                         # t3 | t4
host = "../../kernel/kernel.abix"   # 宿主产物：接口身份来自这里
host_build_id = "0x…"               # t4 必填；32 位十六进制
loader = "vendor-aes"               # 宿主 registry 的 loader_id（仅记录）
metadata_transport = "encrypted"    # embedded | encrypted | sidecar
image_layout = "standard"           # standard | virtualized
```

| 字段                 | 类型   | 说明                                                    |
| -------------------- | ------ | ------------------------------------------------------- |
| `tier`               | string | `t3`（声明接口）或 `t4`（原生内部布局，按宿主构建发版） |
| `host`               | string | 宿主产物路径或名字；必填                                |
| `host_build_id`      | string | 宿主 128 位 ELF BuildID；`t4` 必填                      |
| `loader`             | string | 宿主 registry 的 `loader_id`；只记录，AMC 不解释        |
| `metadata_transport` | string | 元数据如何到达宿主；`encrypted` 禁止跑布局 coverage     |
| `image_layout`       | string | `standard` 或 `virtualized` 的 pre-pack 镜像            |

未知字段、未知枚举值和超过 ABIX 上限（64 个依赖、256 个 capability、255 字节名字）都会使构建失败。`t4` 还拒绝 `[[adapt]]`：T4 模块拥有宿主布局，值形状适配只会掩盖漂移。

### `[[requires]]` — 模块需要的宿主接口

```toml
[[requires]]
interface = "IRenderBackend"   # 必须由宿主产物提供
min = "1.0.0"
max = "1.9.9"                  # 省略 = 任意版本
abi_hash = "0x…"               # 可选的精确 ABI pin
```

`min`/`max` 是宿主产物的**模块**版本闭区间，`min` 默认 `0.0.0`，省略 `max` 表示 `ANY_VERSION`。所需的接口名会在宿主产物里被证明；它不是第二个版本区间（ABIX 没有 require 侧的接口版本）。`abi_hash` 是宿主的 `ABIHash`，`0x` 可省略。若 require 的接口正是本产物定义的接口，则自相矛盾，构建失败。

`amc build` 把这些事实写进 `.abix.meta`；`amc plugin manifest` 再读回来生成 `abix_plugin_query`：

```bash
amc plugin manifest out/mod.abix --host out/kernel.abix -o amc_plugin.c
```

生成器把所有 `[[requires]]` 归并到同一个宿主模块，取模块版本区间的交集，并拒绝落在区间外的宿主产物。`[[provides]]` 在宿主声明了同一契约时使用宿主的 `interface_id`；同名但契约不同则报错。

### `[[provides]]` — 模块实现的接口

```toml
[[provides]]
interface = "IOverlay"   # 必须由本文件的 [[interface]] 定义
```

AMC 无法证明的能力一律报错而不是猜测：名字必须匹配同一产物里的 `[[interface]]`。 capability 携带的是**宿主的** `interface_id`，不是本地重算的哈希。

### `[options]` 与 `[default]`

```toml
[options]
allow_bring_expose_conflict = false   # true：warning 并继续，expose 优先
exception_barrier = "none"            # none | fallback（捕获逃逸的 C++ 异常）

[default]
encoding = "utf8"                     # bring 适配的默认字符串编码（utf8、gbk 等）
```

`[options].allow_bring_expose_conflict` 控制同一递归声明上 `[[amc(expose)]]` 与 `[[amc(bring)]]` 冲突时的行为（默认 fail-closed）。`[options].exception_barrier = "fallback"` 为生成的 C++ thunk 加 `try`/`catch`，在不使用 `abix_result_*` 时也能上报逃逸异常：非 void thunk 返回 `int` 状态（`0` 成功、`1` 异常、`2` null/非法 out 指针）并追加 `R *out` 与 `abix_str8 *error` 参数（void thunk 只追加 `abix_str8 *error`）；错误消息是 UTF-8 借用视图，在下一次同线程 fallback 调用前有效。返回 `abix_result_*` 的函数保留 typed error 契约。该选项会改变注册的 ABI 签名，因此消费者与投影会看到 status/out/error 形状；消费者侧类投影会把错误重新抛出为 `std::runtime_error(message)`。默认值 `"none"` 保持普通 C ABI 签名。`[default].encoding` 在目标 `.abix` 没有固定编码时作为默认字符串编码。旧的 `[[import]]` / `[[export]]` 以及语言级旧 `[[*.expose]]` 表都会带迁移诊断被拒绝。

### `[[expose]]`

每个文件恰好一个 `[[expose]]`，用于选择语言前端以及导入到 ABIX 契约的源码（源码 → ABIX）。

| 字段               | 类型               | 说明                                                                  |
| ------------------ | ------------------ | --------------------------------------------------------------------- |
| `language`         | string             | `cpp` 或 `rust`。（`lua` / `zig` 无前端，只用于 `amc generate -l`。） |
| `files`            | string[]           | 要扫描的源/头文件（相对 `.abic.toml` 所在目录）                       |
| `symbols`          | string[]           | 构成导出 ABI 表面的类型与函数                                         |
| `flags`            | string[]           | 传给前端的编译 flag（可选）                                           |
| `compile_commands` | string             | `compile_commands.json` 路径；存在时替代 `flags`（可选）              |
| `triple`           | string             | LLVM target triple；`host` 表示工具链默认；省略时使用 host            |
| `output`           | string 或 string[] | 可选的 `.abix` 输出路径（相对构建目录）；导入/桥接模式可省略          |

`files` 为必填；`symbols` 是显式导出清单，当源内属性标记（如 `[[amc(expose)]]`）已经选中声明时可以省略。AMC 只扫描列出的文件，而非整个项目。对 `cpp` 与 `rust` expose，`triple` 决定编译器 target，从而决定 mangling ABI（Itanium 或 MSVC）、布局与调用约定；`[target]` 只保存可选的数据模型断言，不选择编译器。

`symbols` 是契约，不是过滤器：每一项都必须匹配到导入文件中的声明。拼错、改名或条件编译导致声明不存在时，构建会以 `symbol '<name>' was not found in the imported files` 失败，而不是产出一个悄悄变小的 artifact。

### `[[owned]]` — 释放策略

| 字段      | 类型   | 说明                     |
| --------- | ------ | ------------------------ |
| `type`    | string | 由库管理生命周期的值类型 |
| `create`  | string | 工厂函数名（可选）       |
| `destroy` | string | 释放函数名（必填）       |

`create`（若存在）必须返回该 owned 类型本身或其指针；`destroy` 必须恰好接受一个这样的 handle，并返回 `void` 或整数状态码。

### `[[contract]]` — 逐交互所有权

| 字段       | 类型     | 说明                                        |
| ---------- | -------- | ------------------------------------------- |
| `function` | string   | 契约所描述的函数                            |
| `returns`  | string   | 返回值的模式：`borrowed` / `owned` / `copy` |
| `release`  | string   | `owned` 返回值的释放函数名                  |
| `params`   | string[] | 各参数位置的模式                            |

所有权是**契约而非布局事实**：永不参与 `TypeID` / `LayoutHash` / `ABIHash`。缺失即 `unspecified`，reader **不得**推断为 `borrowed` 或 `owned`。见 [`ABI-SPEC.md`](https://github.com/Sukanle/ABIX/blob/main/.agents/ABI-SPEC.md) §9。

除 `borrowed`/`borrow`、`owned`/`owned-view`、`copy` 以外的模式词 fail-closed。`returns = "owned"` 时 `release` 必须接受一个与返回值兼容的 handle 并返回 `void` 或整数状态码；`params` 数量不能超过函数声明的参数个数。`[[implements]]` 绑定在本地接口与 `interface_ref` 接口上都会按接口方法校验调用签名（本地接口可以用 `void*` 泛型 handle 方法参数，由具体指针适配器收窄）。这些校验在源内属性覆盖 TOML 后的生效配置上执行，覆盖不能绕过校验。

### `[[error]]` — 错误边界

| 字段        | 类型       | 说明                                                                                                    |
| ----------- | ---------- | ------------------------------------------------------------------------------------------------------- |
| `function`  | string     | 契约所描述的函数                                                                                        |
| `domain`    | string/int | **必填。** 非零 64 位错误身份域（例如 `"0x1003000000000001"`）；缺少该字段的 v1 声明会被拒绝            |
| `condition` | string/int | 失败对应的通用条件（EPCD 拼写，如 `invalid_argument` 或 `std::errc::io_error`；默认 `unknown`）         |
| `status`    | string     | `return`（默认）或 `parameter`；当返回值是聚合时还有 `return_field`（`abix_result_*` 返回值会自动生成） |
| `success`   | int        | 表示成功的状态值（默认 `0`）                                                                            |
| `value`     | int        | 承载结果值的参数下标（返回值为结果时可省略）                                                            |

错误契约使用 v2：`domain` 必填，并作为稳定错误身份记录；`condition` 把失败映射到冻结的 EPCD `GenericCondition`，使不同错误域之间仍可比较。消费者可以按数字保留未知状态，而不是折叠成通用失败。AMC 不再读取 v1 错误 schema；缺少 `domain` 的声明会在构建时失败并给出迁移诊断。它让后端把裸 C 状态码变成类型化结果；语言原生的异常/panic **不得**穿越 ABI 边界。`status = return_field` 时状态与结果值是返回记录的两个字段：`[[bring]]` 生成返回 `abix_result_*` 的 thunk 时会记录 `return_field` 及其状态/值字段下标。源码前端返回 `abix_result_*` 记录时也会被同样识别，即使声明写的是 `status = "return"`，消费者因此得到类型化的 `Result`。见 [`ABI-SPEC.md`](https://github.com/Sukanle/ABIX/blob/main/.agents/ABI-SPEC.md) §6.1。

### `[[error-set]]` — 命名错误码表

错误边界可以通过 `error_set = "Name"` 引用一个命名的错误集。错误集为失败码提供稳定的数字身份与通用条件，不改变边界契约本身。

| 字段        | 类型       | 说明                                                    |
| ----------- | ---------- | ------------------------------------------------------- |
| `name`      | string     | **必填。** 唯一名称；错误集身份是名称的哈希             |
| `domain`    | string/int | 可选的非零域；所有引用它的 `[[error]]` 必须使用同一个域 |
| `condition` | string/int | 未单独映射的错误码使用的默认通用条件                    |

每个 `[[error-set.code]]` 定义一个错误码（在 `[[error-set]]` 上写内联 `code = [{ ... }]` 数组等价）：

| 字段        | 类型       | 说明                                        |
| ----------- | ---------- | ------------------------------------------- |
| `name`      | string     | **必填。** 错误集内唯一的错误码名称         |
| `value`     | int        | **必填。** 非零正整数 `i32`；`0` 保留给成功 |
| `condition` | string/int | 可选，覆盖错误集的默认通用条件              |

C++ 源内属性通过 `codes = [{ name = "...", value = 1, condition = "..." }]` 接受同一列表；每个 code 的 `condition` 可选，非法表或非正值会以 `file:line:column` 诊断使构建失败：

```cpp
struct [[abix(error-set, name = "DemoErrors", domain = "0x1003000000000001",
              codes = [{ name = "invalid_input", value = 1, condition = "invalid_argument" },
                       { name = "denied", value = 2, condition = "permission_denied" }])]] DemoTag {};
```

```toml
[[error]]
function = "bar_process"
domain = "0x1003000000000001"
error_set = "DemoErrors"
success = 0
value = 2

[[error-set]]
name = "DemoErrors"
domain = "0x1003000000000001"

[[error-set.code]]
name = "invalid_input"
value = 1
condition = "invalid_argument"

[[error-set.code]]
name = "denied"
value = 2
condition = "permission_denied"
```

### `[[instantiate]]` — 泛型实例化

| 字段       | 类型     | 说明                                                                                        |
| ---------- | -------- | ------------------------------------------------------------------------------------------- |
| `template` | string   | 泛型实体名（可带限定，如 `abix_std::abix_span`）                                            |
| `args`     | string[] | 规范类型实参，如 `["int32_t"]`                                                              |
| `as`       | string   | 具体实体的导出名（同时作为源码别名生成）                                                    |
| `contract` | string   | 要 lower 到的 ABIX-STD 契约：`sequence-view`、`string-view`、`optional` 或 `result`（可选） |
| `element`  | string   | 契约要求的元素拼写，如 `int`（可选；按指针 pointee 的 `TypeID` 匹配）                       |
| `mutable`  | bool     | 要求非常量数据指针（可选，默认 `false`）                                                    |

**语言前端**负责实例化与约束检查（C++ 为 Clang/Sema）；AMC 协调请求并记录具体 ABI 事实。ABIX 记录具体实体，而非泛型参数。给出 `contract` 时，AMC 还会把具体类型对该契约做 **lowering** 并记录结果：`direct`（类型本身即边界实体）、`needs_adapter`（形状兼容，生成薄适配器）或拒绝。实例化成功**并不**等于满足 ABIX-STD 契约。见 [`ABI-SPEC.md`](https://github.com/Sukanle/ABIX/blob/main/.agents/ABI-SPEC.md) §18。

### `[[view]]` — 容器 accessor 适配

| 字段            | 类型   | 说明                          |
| --------------- | ------ | ----------------------------- |
| `type`          | string | 容器类型（其布局保持 opaque） |
| `data_accessor` | string | 返回数据指针的函数            |
| `size_accessor` | string | 返回元素个数的函数            |

通过 accessor 把容器 lower 成连续序列视图（例如 `std::vector<T>` 的 `data()`/`size()`），不暴露内部布局。AMC 生成薄适配器；借用生命周期与失效条件仍属于调用方契约。

### `[[contract-type]]` — 非模板契约类型

| 字段       | 类型   | 说明                                      |
| ---------- | ------ | ----------------------------------------- |
| `type`     | string | 具体类型（如 `abix_callback`、`DemoMap`） |
| `contract` | string | ABIX-STD 契约：`callback` 或 `opaque`     |

用于非模板的契约类型（回调结构体，或 opaque 的 Map/Set 句柄），无需 `[[instantiate]]`。`opaque` 类型经 accessor 操作使用，不消费其布局。

### `[[range]]` — 可迭代范围适配

| 字段            | 类型   | 说明                          |
| --------------- | ------ | ----------------------------- |
| `type`          | string | 容器类型（其布局保持 opaque） |
| `size_accessor` | string | 返回元素个数的函数            |
| `at_accessor`   | string | 返回下标 `index` 处元素的函数 |

把非连续容器暴露为可迭代范围（长度 + 索引访问），不假设连续内存。

### `[[bring]]` — 消费端目标 artifact 与能力生成

`[[bring]]` 有两种用途：

1. 消费端目标 artifact（ABIX → 源码）：一个 `[[bring]]` 条目可声明 `artifact = "vendor/libfoo.abix"`（字符串或字符串数组），指向 C++ `bring` 声明和 `amc generate -p iwyu` 使用的目标 `.abix`。
2. 类型能力生成（旧 `[[expose]]`，字段不变）：

| 字段          | 类型     | 说明                                           |
| ------------- | -------- | ---------------------------------------------- |
| `type`        | string   | 要暴露的具体类型（如 `widget::MemoryHistory`） |
| `methods`     | string[] | 要暴露的成员函数名（含继承自基类的方法）       |
| `constructor` | string[] | 构造函数参数拼写（省略/为空 = 默认构造）       |
| `destructor`  | bool     | 是否生成销毁入口（默认 `true`）                |
| `opaque`      | bool     | 消费者视为不透明句柄（默认 `true`）            |

C++ 前端生成 `abix_<Type>_create/_destroy/_<method>` **thunk** 并登记为 ABI 实体，生产者与消费者都无需手写适配器。仅支持 public 成员，且只接受桥接能表达的表示：无法确定的参数/返回类型会被拒绝（`... needs a contract`）而不是猜测。签名里出现 ABIX-STD 边界类型（`abix_span_*`、`abix_str_*`、`abix_result_*`）时会自动记录对应契约；原生 STL 参数类型需要显式的 `[[adapt]]` 映射。`abix_result_*` 返回值会自动绑定错误边界（见 `[[error]]`）。

### `[[cpp.bring]]` — 显式 C++ 自由函数导出

| 字段       | 类型     | 说明                                                                                  |
| ---------- | -------- | ------------------------------------------------------------------------------------- |
| `function` | string   | 源码函数的限定名（如 `math::add`）；必须是自由函数或命名空间函数                      |
| `as`       | string   | 导出的 C 符号名；默认 `abix_<净化后的限定名>`（重载在省略 `as` 时追加确定性身份后缀） |
| `params`   | string[] | 可选，按顺序的 ABI 参数类型拼写，用于选择单个重载（如 `["int32_t", "double"]`）       |
| `returns`  | string   | 可选，返回类型拼写，作为额外的选择器校验（如 `int32_t`）                              |

源函数不必是 `extern "C"`。AMC 将其记录到 ABI 中，并在 `[thunks]` 源里生成一个调用源函数的小型 `extern "C"` wrapper。只接受桥接能表达的表示：参数可以使用声明的 `[[adapt]]` 映射，返回值必须 layout-safe（`abix_result_*` 返回值会自动绑定错误边界）。重载函数需要显式 `params`（可选 `returns`）选择器选中一个重载；类型拼写会解析到 ABI 类型身份，因此 `int32_t` 等固定宽度别名可以匹配记录中的 `int`。没有选择器的重载集合 fail-closed 并列出候选签名；选择器匹配 0 个或多个重载同样报错。重载省略 `as` 时符号追加确定性身份后缀（`abix_<name>_<identity>`）。该 wrapper 同时投影为 ABI 函数条目，消费者可以像调用其他函数一样通过 `.abix` 契约解析它。导入文件是 C++ 模块接口（`.cppm` / `.ixx` / `.cxxm`）时，生成的 thunk 改为发出 `import <module>;` 而不是 `#include` 该文件；构建需把接口编译为 BMI 并提供给 thunk 编译器。

### C++ 源内标记 — `[[abix(...)]]` 与 `[[amc(expose)]]`

`[[amc(expose)]]` 不接受参数，在导出的 record 或自由函数上写它即可自动选中，无需 `[[expose]].symbols` 或 `[[cpp.bring]]` 条目；同名函数的源内标记会覆盖 TOML 的 `[[cpp.bring]]` 声明。自由函数的 C ABI 入口名由 `[[abix(expose, name = "symbol")]]` 指定（`name` 可选，必须是合法 C 标识符且在导出函数间唯一）；它可与 `[[amc(expose)]]` 同用或单独使用，源内 `name` 覆盖 TOML 的 `as`。旧的 `[[amc(expose, as = "...")]]` 写法会 fail-closed 并给出迁移诊断。C++ 语法要求属性位于 `export` 之后，且类/结构体的属性位于 class-key 之后（`export struct [[amc(expose)]] Point { ... };`、`export [[amc(expose)]] int64_t add(Point a, Point b);`）。

在 public 成员函数与构造函数上写 `[[amc(expose)]]` 会为所属类型合成 opaque-handle 能力，等价于 `opaque = true`、`destructor = true` 的 `[[bring]]` 条目：

```cpp
struct Counter {
    [[amc(expose)]] explicit Counter(int start) : value(start) {}
    [[amc(expose)]] int32_t get() const { return value; }
    [[amc(expose)]] void add(int32_t delta) { value += delta; }
    int32_t hidden() const;   // 未标记：不生成 thunk，也不进入 ABI
};
```

每个不同的已标记成员函数名生成 `abix_<Type>_<method>` thunk（与 `[[bring]]` 一样按名匹配，因此同名重载集合会被一并导出）。已标记的构造函数提供 `create` 的参数拼写；同一类型标记多个构造函数会被拒绝。`destroy` 默认生成；未标记的成员函数不导出。成员能力导出不要求 record 自身也带标记；仅带 `[[amc(expose)]]` 且没有成员标记的 record 仍是普通数据 record。源内合成的能力会覆盖同类型匹配的 TOML `[[bring]]` 条目。`[[amc(expose)]]` 在 record、成员函数与自由函数上都不接受参数；自由函数的 ABI 入口名使用 `[[abix(expose, name = "...")]]`（仅自由函数），未知参数以 `file:line:column` 诊断 fail-closed。

`[[abix(...)]]` 在 C++ 声明旁直接声明契约；由于 Clang 不认识该 vendor 属性并会将其从 AST 丢弃，AMC 扫描声明的原始源码前缀。每个属性由属性种类与可选的 `key = value` 参数组成；值可以是字符串、整数或字符串数组。附在 record 上时 `type`/`name` 默认为该 record 的限定名；附在函数上时 `function` 默认为该函数的限定名。

| 源内属性                    | 等价 TOML            | 参数（种类之后）                                                                     |
| --------------------------- | -------------------- | ------------------------------------------------------------------------------------ |
| `[[abix(owned, ...)]]`      | `[[owned]]`          | `type`、`create`、`destroy`                                                          |
| `[[abix(contract, ...)]]`   | `[[contract]]`       | `function`、`returns`、`release`、`params = ["..."]`                                 |
| `[[abix(error, ...)]]`      | `[[error]]`          | `function`、`domain`（必填）、`condition`、`error_set`、`status`、`success`、`value` |
| `[[abix(error-set, ...)]]`  | `[[error-set]]`      | `name`、`domain`、`condition`、`codes = [{ name, value, condition }]`                |
| `[[abix(interface, ...)]]`  | `[[interface]]`      | `name`、`version`、`methods = ["..."]`                                               |
| `[[abix(implements, ...)]]` | `[[implements]]`     | `interface` 或 `interface_ref`、`type`、`methods = ["..."]`                          |
| `[[abix(expose, ...)]]`     | `[[cpp.bring]]` `as` | `name`（仅自由函数；指定 C ABI 入口名）                                              |

`[[amc(ignore)]]`（可选 `reason = "..."`）是 `[[ignore]]` 的源内等价写法：它会选中该声明并显式接受不支持的构造（例如 union 或 packed record），而不是 fail-closed；匹配不到任何不支持构造的 ignore 标记会像 TOML 条目一样产生警告。

函数或方法上的 `[[amc(adapt, param = "name"|index, target = "abix_...")]]` 将该声明的一个参数槽位适配到 ABIX-STD 边界类型。`param` 是声明的参数名或从 0 开始的参数索引（不计隐式 `this`）；`target` 是完整边界类型拼写——`std::string`/`std::string_view` 使用 `abix_str8`/`abix_str16`/`abix_str32` 或已知的 `abix_text_<encoding>`，`std::vector`/`std::span` 使用 `abix_span_<element>`。没有独立的 `native`、`element`、`encoding` 或 `owned` 字段：C++ 参数类型来自 Clang，target 名称是边界契约的唯一真相。

```cpp
[[amc(expose)]]
[[amc(adapt, param = "text", target = "abix_text_gbk")]]
int32_t gbk_len(const std::string& text);

[[amc(expose)]]
[[amc(adapt, param = 0, target = "abix_span_i32")]]
int32_t sum_values(const std::vector<int32_t>& values);
```

该映射仅作用于所附着的声明，并覆盖该参数槽位上的模块级 TOML `[[adapt]]` 默认；未标记的声明继续使用 TOML 默认。同一 native 类型可以在不同函数中使用不同 target，同一函数内两个参数也可以通过各自槽位映射到不同 target。返回槽位使用单独形式：`[[amc(adapt, returns = "abix_owned_str8")]]`（或 8 位的 `abix_owned_text_<encoding>`，以及 `std::vector<T>` 的 `abix_owned_span_<element>`）；借用视图 target 会被拒绝，且同一属性不能同时混用 `returns` 与 `param`/`target`。未知参数名/索引、重复槽位映射、不支持的 native 类型和不适配的 target 拼写都会在属性自身的 `file:line:column` 处 fail-closed。

```cpp
[[amc(expose)]]
[[amc(adapt, returns = "abix_owned_str8")]]
std::string title() const;

[[amc(expose)]]
[[amc(adapt, returns = "abix_owned_span_i32")]]
std::vector<int32_t> values();
```

属性参数与对应 TOML 表一致，并走同一套 resolver。携带 `[[abix(...)]]` 的声明即使没有 `[[expose]].symbols` 也会被选中并提取到 ABI；但 `[[abix(...)]]` 只登记契约事实——要导出 C ABI 符号仍需 `[[amc(expose)]]`、`[[cpp.bring]]` 或 `[[bring]]`。源内属性会以源优先方式合入内存配置：身份（`owned.type`、`contract.function`、`error.function`、`error-set.name`、`interface.name` 或 `implements` 的 type/interface 目标）与源属性匹配的 TOML 条目会被替换，不相关的 TOML 条目保留。生效配置的来源记录在 `.abix.meta` 的 `[[config_source]]` 条目中，包含 `table`、`identity`、`origin = "source" | "toml"`、可选的 `attribute`（如 `abix(contract)`）与 `value`（如 `[[abix(expose)]]` 的名字）以及源位置 `file`/`line`/`column`；被覆盖的 TOML 条目只记为 source，未被覆盖的 TOML 条目保留 `origin = "toml"`。上述 `[[owned]]`/`[[contract]]`/`[[implements]]` 签名交叉校验在覆盖合并之后执行，因此源内覆盖同样必须满足实际函数签名。未知种类/参数、非法值或无效属性都会以 `file:line:column` 诊断 fail-closed。AMC 自身的 Clang 分析会抑制未知属性告警；用户编译器仍可能对该 vendor 属性发出告警。

### C++ 消费端 `bring` 标记 — `[[amc(bring)]]` 与 `[[abix(bring, ...)]]`

`bring` 是消费端从 ABIX 进入源码的方向。消费文件列在 `[[expose]].files` 中，`[[bring]].artifact` 指定目标 `.abix`。支持两种声明形式：

```cpp
// 完整 C++ 声明 + 默认配置
struct [[amc(bring)]] Point;
[[amc(bring)]]
int64_t add(Point a, Point b);

// 仅属性空声明（分号结尾）：由属性参数解析签名
[[abix(bring, name = "add", params = ["Point", "Point"], returns = "int64_t")]];
```

`[[abix(bring, ...)]]` 也可附着在真实声明上，支持 `name`（ABIX 规范名）、`symbol`（原生 linker 符号）、`params`、`returns`，以及类型上的 `size`/`align`；显式约束会与目标 `.abix` 和 C++ 布局交叉校验。映射优先级：显式属性 > 目标 `.abix` 边界类型 > TOML `[[adapt]]` > `[default].encoding` > 内置默认（`std::string`/`std::string_view` 映射到文本视图，`std::vector`/`std::span` 映射到 span 视图；目标 `.abix` 已记录的边界类型优先）。

AMC 会按目标 `.abix` 校验声明（0 个或多个匹配 fail-closed）；前向声明类型只有在目标 `.abix` 提供 layout 时才通过；生成的声明与实现配对，消费者直接调用声明的函数（如 `add`）。输出路径：

- HPP/CPP 输入：`generated/abix/bring.hpp` + `generated/abix/bring.cpp`；
- `.cppm`/`.ixx`/`.cxxm` 模块输入：`generated/abix/bring.cppm`，导出模块名 `skl.amc.generated.<输入模块名>`（用输入模块名替换 package 段）。

生成的 wrapper 在链接期直接调用目标原生符号，并生成 `sizeof`/`alignof`/`offsetof` 与函数签名的 `static_assert` 校验。同一函数同时带 `[[amc(bring)]]` 与 `[[amc(expose)]]` 时默认报错；`[options].allow_bring_expose_conflict = true` 时降级为 warning 且以 `expose` 为准。`bring` 声明不写回 `.abix` 导出面。独立 `a.bring` 文件、 Rust/Zig bring 标记与自动依赖闭包暂缓；没有 layout 来源的前向声明直接报错。

### Rust 源内标记 — `#[amc(expose)]`、`#[abix(expose, ...)]` 与 `#[abix(owned|contract|error|error-set|interface|implements)]`

Rust 前端扫描附着在自由函数与 `struct`/`enum`/`union` 定义上的属性。`#[amc(expose)]` 自动选中声明，无需 `[[expose]].symbols` 或 `[[rust.bring]]` 条目。在类型定义上，配套的 `amc-rust-macros` proc-macro（位于 `tools/amc-rust-macros`）会注入 `#[repr(C)]`，源扫描器把带标记类型视为 C 布局；在自由函数上则选择生成导出 wrapper。`#[abix(expose, name = "<symbol>")]` 为自由函数指定 C ABI 入口名：`name` 可选，必须是合法 C 标识符且在导出函数间唯一；它可以与 `#[amc(expose)]` 同用或单独使用，源内选择会覆盖匹配的 TOML `[[rust.bring]]` 条目（包括其 `as`）。`#[amc(expose)]` 不接受参数；其上的 `as`、未知 `#[amc(...)]`/`#[abix(...)]` 种类、类型上的 `#[abix(expose)]`、字段/参数上的标记以及带 receiver 的方法都会以 `file:line:column` 诊断 fail-closed。带源内标记的函数与 `[[rust.bring]]` 一样经过参数/返回值 `[[adapt]]`、owned `Box` 与 `[[contract]]` 校验，并在省略 `[thunks]` 时写到 `generated/abix/bridge.rs`。标记会记录 `[[source_origin]]`，并在 `.abix.meta` 中显示为 `origin = "source"` 的 `[[config_source]]` 条目；未被覆盖的 TOML `[[rust.bring]]` 条目保留 `origin = "toml"`。

契约属性沿用 C++ 同名与同参数：类型定义上的 `#[abix(owned, ...)]`，函数上的 `#[abix(contract, ...)]`/`#[abix(error, ...)]`，类型定义上的 `#[abix(interface, ...)]`/`#[abix(error-set, ...)]`（也可写 `error_set`），以及具体类型上的 `#[abix(implements, ...)]`。前端解析字符串/整数/布尔参数、数组与数组表（用于 `error-set` 的 `codes`），并与 C++ 共用同一个 sidecar 写出器校验；生成的 `.attrs.toml`（`[[owned]]`、`[[contract]]`、`[[interface]]`、`[[implements]]`、`[[error]]`、`[[error-set]]`）走同样的源优先合并、签名交叉校验与 provenance。proc-macro 对类型定义上的 `#[abix(...)]` 同样注入 `#[repr(C)]`；源内 `owned`/`contract` 条目也会参与 Rust 前端自身的 wrapper 合成（auto Box thunk 与 owned 契约）。未知种类/参数、参数类型错误，以及附着在字段或参数上的契约属性，都会以 `file:line:column` 诊断 fail-closed。

### `[[zig.bring]]` — 显式 Zig ABI 函数

| 字段       | 类型     | 说明                                     |
| ---------- | -------- | ---------------------------------------- |
| `function` | string   | ABI 函数名，由 `[[expose]].symbols` 选择 |
| `symbol`   | string   | native symbol；默认等于 `function`       |
| `returns`  | string   | ABI 返回拼写；默认 `void`                |
| `params`   | string[] | 按顺序的 ABI 参数拼写                    |

Zig 源码前端只解析可证明的 FFI 子集。由 `comptime` 导出、或声明在未列入 `[[expose]].files` 的 `@import` 模块中的函数无法从源码读取。`[[zig.bring]]` 用于写出它的具体 C 签名；每个拼写都必须在已解析的 layout/类型与 primitive 中解析，且函数名不能与已解析声明冲突。它是显式契约而非推断，函数仍需出现在 `[[expose]].symbols` 中。该表不解析、不执行 Zig 代码。

### `[thunks]` — 生成 thunk 源的路径覆盖

| 字段     | 类型   | 说明                                                                                    |
| -------- | ------ | --------------------------------------------------------------------------------------- |
| `output` | string | 可选，显式指定生成的 C/C++/Rust 桥接源路径；省略时使用下方标准 `generated/abix/` 布局。 |

省略 `[thunks]` 时，C++ 桥接源写到 `.abic.toml` 所在目录下的 `generated/abix/bridge.cpp`，Rust wrapper 源写到 `generated/abix/bridge.rs`（目录不存在时自动创建）。显式配置 `output` 时保留旧的单文件覆盖行为，不生成标准布局。

### 生成的桥接布局（`generated/abix/`）

未显式配置 `[thunks].output` 的构建会在 `.abic.toml` 旁生成标准桥接布局：

- `bridge.cpp`（C++：`[[amc(expose)]]`、`[[cpp.bring]]`、`[[bring]]` wrapper）或 `bridge.rs`（Rust `[[rust.bring]]` wrapper）。`bridge.cpp` 中的头文件按桥接目录相对包含（`../../<header>`），使生成源可从 `generated/abix/` 直接编译。生成类型能力的 C++ thunk 会 import `skl.abix.interface` 与 `skl.abix.conf` 模块并直接定义 `abix_module_query`，manifest 版本来自 `skl::abix::MANIFEST_VERSION`。带原生字符串/序列参数适配的 thunk 还会 import `skl.abix.std`，字符串边界记录则包含 `SKL/ABIX/CABI/STD/String.h`。
- `metadata.c`：把该 artifact 的 ABIX Metadata Region 嵌入 `.abix.metadata` section（PE 为 `.abix`，Mach-O 为 `__DATA,__abix_metadata`）的 C 翻译单元。用 C 编译器编译并把对象（即 `metadata_table.o`）链接进生产者后，`amc metadata --from-elf` 与 loader 就能从构建产物读取模块契约。
- `manifest.json`（`amc.bridge/1`）：确定性索引，包含 package 身份、语言、相对配置目录的 bridge 路径（无桥接源时为 `null`），以及每个 export 的配置 `output`、`.abix` 副本名、metadata 源文件名与其 C 符号。
- 每个导出 `.abix` 的逐字节相同副本。单 export 使用 `metadata.c` 与 `amc_metadata_region`；多 export 使用 `metadata_<stem>.c` 与 `amc_metadata_region_<stem>`，并对冲突的 artifact 名称去重。

`[[zig.bring]]` 目前不生成桥接源，因此 Zig 构建不会创建该布局。

当 artifact 带有具备构造函数和析构函数的 exposed handle 类型时，`amc generate -l cpp` 还会写出消费者侧类投影 `amc_class_projection.cppm`，模块名为 `skl.amc.generated.<package>.classes`。它保留生产者的类名/命名空间以及标准库方法签名（`std::string`、`std::string_view`、`std::vector<T>`、primitive），在边界 thunk 与 owned view 之间转换；在 `[options].exception_barrier = "fallback"` 下把捕获的异常重新抛出为 `std::runtime_error(message)`。生成的类方法均为 `const`，wrapper 为 move-only；消费者像普通 C++ 模块一样编译模块接口对象并与生产者库链接，同一份消费者代码即可在生产者源码头与二进制投影之间切换。不支持的 record/指针方法签名会被跳过，不会猜测。

### `[[adapt]]` — native↔ABIX-STD 参数适配

| 字段       | 类型   | 说明                                                                                                                                                                                                             |
| ---------- | ------ | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `native`   | string | 原生种类：`std::string`、`std::string_view`、`std::vector`、`std::span`、`String`、`&str`、`Vec`、`&[T]`、`Option` 或 `Box`                                                                                      |
| `target`   | string | 参数被马歇尔到的 ABIX-STD 边界类型（如 `abix_str8`、`abix_span_i32`、`abix_owner_<T>`、`abix_owned_str8`、`abix_owned_span_<T>`）                                                                                |
| `element`  | string | `std::vector`/`std::span` 的元素拼写（如 `int32_t`）；其它种类忽略                                                                                                                                               |
| `encoding` | string | 可选 ABIX-STD 字符串编码（`utf8`、`utf16le`、...、`gbk`、`cp932`、`cp949`）。它把 `target` desugar 成 `abix_text_<enc>`，不是参数级注解。`bytes` 没有 typed view；`latin1`、`shift_jis`、`euc_kr` 因歧义被拒绝。 |

STL 类型不能裸穿边界（见 [`ABI-SPEC.md`](https://github.com/Sukanle/ABIX/blob/main/.agents/ABI-SPEC.md) §18）：必须显式声明映射，`[[bring]]` 才会适配使用它的方法。`encoding = "gbk"` 是配置糖：target 变成 `abix_text_gbk`，编码进入类型身份，而不是参数上的一行备注。源内 `[[amc(adapt, param = ..., target = ...)]]` 标记会按源优先覆盖所附着声明对应参数槽位上的模块级默认（见 C++ 源内标记小节）。命中后生成的 thunk 参数取边界类型，并在调用点马歇尔回原生类型（`std::string(data, len)`、`std::vector<T>(data, data + len)` 等）；适配器被真正生成并链接，绝不推断。

**Owned 返回值：** 返回值使用 owned 的 ABIX-STD 拷贝，由消费者释放：`std::string`/`std::string_view` 映射到 `abix_owned_str8`（或 8 位的 `abix_owned_text_<encoding>`），`std::vector<T>` 映射到 `abix_owned_span_<T>`。模块级 `[[adapt]]` 中 target 为 owned 类型时应用于返回槽位（借用 target 仍应用于参数槽位）；源内标记写作 `[[amc(adapt, returns = "abix_owned_str8")]]`。生成的 thunk 在堆上分配值并填充 `view` 与 `owner` 封装（mode 为 `ABIX_OWNER_OWNED`，`owner.destroy` 释放分配），消费者通过 `owner.destroy(owner.object)` 或生成的 owned-view RAII wrapper 释放。返回借用视图会被拒绝以避免悬垂。Rust 的 `String`/`&str`/`Vec`/`&[T]`/`Option` 通过 `[[rust.bring]]` 生成 wrapper 和 `#[repr(C)]` 边界结构；`Vec`/`Option` 接受 primitive 或本地 `#[repr(C)]` 元素（owned `Vec` 要求 `Clone`），`Box` 映射为显式 `*mut T` handle，并要求显式 `[[owned]]` create/destroy 与 `[[contract]]` 所有权模式。

### `[[ignore]]` — 显式接受不支持的构造

| 字段          | 类型   | 说明                                                   |
| ------------- | ------ | ------------------------------------------------------ |
| `declaration` | string | 要接受的限定声明名，例如 `ns::PackedHeader` 或 `Value` |
| `reason`      | string | 可选备注，随配置保留；仅用于文档                       |

C++ 前端默认 **fail-closed**：无法在 ABI 模型中忠实表达的声明会带 `file:line:column` 和原因报告，`amc build` 返回非零，而不是写出一份静默遗漏该声明的 artifact。当前覆盖 union、packed record（`__attribute__((packed))`、`#pragma pack`）、匿名 struct/union 成员、字段名冲突和 flexible array member。`declaration` 指定 record 名，也会覆盖其下的诊断（`Anon` 覆盖 `Anon::(anonymous)`）。匹配不到任何诊断的 `[[ignore]]` 会产生警告，避免过期签字悄悄残留。Rust 前端尚未接入同一门禁。

C++ 声明可直接携带 `[[amc(ignore)]]` 或 `[[amc(ignore, reason = "..." )]]` 作为确认；源内标记会自动选中该声明并接受该构造，无需 TOML 条目。

执行 ignore 表示生产者与消费者明确同意被省略的表示，不能替代契约。只有后端会逐字段投影的名字才进入这道门禁：STL、模板和引用拼写按 opaque blob 处理，其内部布局不会污染绑定。

### `[[interface]]` — 命名接口契约

| 字段      | 类型     | 说明                                                                               |
| --------- | -------- | ---------------------------------------------------------------------------------- |
| `name`    | string   | 接口名（身份的一部分）                                                             |
| `version` | int      | 接口版本（默认 `1`）                                                               |
| `methods` | string[] | 接口方法，**顺序即 slot 顺序**；每项是一个已记录函数的名字，其签名成为该方法的契约 |

接口身份是对「名字 + 版本 + 有序方法签名」计算的内容哈希——不是类名，也不是 vtable 地址。它是**契约而非布局事实**，永不参与 `TypeID` / `LayoutHash` / `ABIHash`。见 [`interface_zh.md`](https://github.com/Sukanle/ABIX/blob/main/docs/abix/interface_zh.md)。

### `[[implements]]` — 把具体类型绑定到接口

| 字段            | 类型     | 说明                                                                             |
| --------------- | -------- | -------------------------------------------------------------------------------- |
| `interface`     | string   | 该实现所满足的本地 `[[interface]]`                                               |
| `interface_ref` | string   | `<artifact>#<Interface>`：绑定宿主接口而不是本地声明；与 `interface` 互斥        |
| `type`          | string   | 实现它的具体类型                                                                 |
| `methods`       | string[] | 按 slot 顺序，每个接口方法绑定到一个已记录的适配器函数；数量必须与接口方法数一致 |

`interface_ref` 原样导入宿主 artifact 的 `InterfaceRecord` 与方法契约：capability 与绑定携带 **宿主的** `interface_id` / `interface_version`，绝不在本地重算哈希。模块必须导出接口提到的所有类型；适配器的返回类型、参数顺序与类型必须匹配宿主方法，但适配器自己的名字可以是本地的。同名异契约、宿主缺接口或调用形状不同都会使构建失败。宿主路径相对 `.abic` 文件解析。

绑定把 `(interface_id, slot)` 映射到适配器函数的签名；适配器的第一个参数是对象句柄。ABIX 不规定任何私有 vtable：provider 保留自己的布局与虚函数，适配器是唯一的桥。`amc generate -l cpp` 会把每个接口投影为 `k<Name>Interface`、`k<Name>Version`、`<Name>_<method>_fn` typedef、一个带类型化零基 `Slots` 表（`Traits::slots.<method>`）与期望签名的 `Traits`，并在**每个方法首参都是对象句柄**时生成 `UniqueInterfaceProxy<Traits>` 派生代理类——消费者因此能声明、绑定并调用该接口，而不触碰 provider 的布局。见 [`interface_zh.md`](https://github.com/Sukanle/ABIX/blob/main/docs/abix/interface_zh.md) 与 ABI-SPEC §19。

### `[target]`

| 字段           | 类型 | 说明                                   |
| -------------- | ---- | -------------------------------------- |
| `pointer_bits` | uint | 可选断言；存在时必须为 `64`            |
| `c_long_bits`  | uint | 可选断言；`32` 或 `64`，否则由 OS 推导 |

`[target]` 是可选**断言块**，不是第二份 target facts。具体 arch、OS、ABI、指针宽度和端序都由 `[[expose]].triple` 推导并记录到 artifact；断言与推导结果冲突是配置错误。

`arch`、`os`、`abi`、`endianness` 已移除，并会带迁移提示被拒绝。运行期验证仍读取 artifact 中记录的 facts；未知事实报告为 `unverifiable`，而不是假定兼容。见 [`ABI-SPEC.md`](https://github.com/Sukanle/ABIX/blob/main/.agents/ABI-SPEC.md) §10。

> **平台支持：** AMC 与 ABIX 只支持 64 位平台；32 位和 16 位目标会被拒绝。见[平台支持](../architecture/platform-support_zh.md)。

> **平台支持：** `pointer_bits` 必须为 `64`。AMC 与 ABIX 只支持 64 位平台；32 位和 16 位目标会被拒绝。见[平台支持](../architecture/platform-support_zh.md)。

## 运行模式

### `static`

所有 ABI 信息在编译期确定，生成 `constexpr` 元数据和 `MapPrivate`。

```
.abic → AMC → .abix → AMC → .abix.hpp → Compiler → inline
```

### `dynamic`

所有 ABI 信息在运行时加载，通过 `mmap` + Registry 动态查询。

```
.abic → AMC → .abix → Runtime → mmap → Registry → 动态查询
```

### `hybrid`（推荐）

已知 ABI 走静态路径，未知 ABI 走动态路径。

```mermaid
flowchart TD
    A[".abix"]

    A --> B["Known ABI"]
    A --> C["Unknown ABI"]

    B --> B1["Compile-time"]
    B1 --> B2["MapPrivate"]
    B2 --> B3["zero/low overhead"]

    C --> C1["Runtime"]
    C1 --> C2["Registry"]
    C2 --> C3["dynamic compatibility"]
```

## 与 .abix 的关系

```mermaid
flowchart TD
    A[".abic<br/>Intent/Policy"]
    B["AMC"]
    C[".abix<br/>ABI Artifact<br/>+ ABI IR"]

    A --> B
    B --> C
```

- `.abic` 是输入：描述意图
- `.abix` 是输出：记录事实
- AMC 是编译器：从意图产生事实

**Source of Truth 永远是 `.abix`**，而非 `.abic`。`.abic` 只在构建时使用，运行时不参与。

## 最小示例

仅导出一个类型，其余使用默认配置：

```toml
[package]
name = "minimal"
version = "1.0"

[[expose]]
output = "build/minimal.abix"
language = "cpp"
files = ["src/foo.hpp"]
symbols = ["Foo"]

```

AMC 会记录编译器实际使用的 target 事实，并为可选契约补全默认值。

## 设计原则

1. **声明式**：描述"要什么"，而非"怎么做"
2. **人可读**：TOML 格式，便于手写和版本控制
3. **可补全**：所有可选字段都有合理默认值
4. **与版本解耦**：包 `version` 独立于 `.abix` 格式版本
5. **仅构建时使用**：运行时不依赖 `.abic`
6. **契约是增量的**：所有权/错误/目标段可选，且永不改变 `TypeID` / `LayoutHash` / `ABIHash`
