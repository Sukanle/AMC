# AMC 模块边界（A0）

状态：**A0 已冻结；A1/A4/A5 已落地；A2/A3/A6 核心完成**。本文定义 Frontend、IR、Pass、Backend、Compilation 和 Interfaces 之间的契约；剩余工作是边界收敛和长期清理，而不是重新设计架构。

## 目标

- 以 ABIX IR 为中心，而不是围绕某一种源语言组织功能。
- 明确并逐步机械化检查模块依赖方向。
- 迁移过程中保持现有 interop/conformance 测试通过。

## AMC 编译边界

AMC 是**编译前**的语义分析与代码生成工具链。它负责解析源语言语义、构建 IR、执行 ABI 降低，并生成 ABI 契约和源代码产物。

AMC **不负责**语言实际编译、机器码生成、优化和链接；这些工作由用户自己的工具链完成。AMC 可以生成辅助 TU、调用编译器前端、请求模板实例化信息，但不能演变成独立的编译器驱动、构建系统或优化器。

由此得到：

- `.abix` / `.semantic` / `.lowering` 是契约和生成输入，不是目标文件或机器码；
- Compilation 模块只编排 frontend/pass/backend，不替代用户的编译器或链接器；
- 生成绑定止于源码级产物和 ABI 声明。

## 模块

| 模块        | 职责                     | 拥有                                                     |
| ----------- | ------------------------ | -------------------------------------------------------- |
| Frontend    | 理解源语言并输出 IR      | 语言解析、AST 提取、源码语义                             |
| IR          | 表达与语言无关的接口语义 | 类型、身份、ABI 映射、所有权、生命周期、错误、版本、能力 |
| Pass        | 验证和转换 IR            | 规范化、验证、兼容性、lowering                           |
| Backend     | 从已验证 IR 生成目标文件 | C++/Rust/Zig/Protobuf/gRPC 生成器                        |
| Compilation | 编排一次接口编译         | Context、Session、Pipeline、Cache、构建选项              |
| Interfaces  | 对外暴露编译能力         | CLI、MCP、LSP、SDK                                       |

支撑模块：`Artifact`、`Diagnostics`、`Platform`、`Serialization`、`Query`、`Support`。

## 私有实现与 CodeIn

公共接口就是模块接口 `packages/<pkg>/modules/*.cppm`。语言相关实现是模块分区，任何接口都不会出现 Clang、后端内部结构或生成代码辅助：

| 路径                                                   | 职责                                                            |
| ------------------------------------------------------ | --------------------------------------------------------------- |
| `packages/impl/modules/private_emitters.cppm`          | C++ emitter 声明（`Emit`、`Output`）                            |
| `packages/impl/modules/private_cppnames.cppm`          | C++ 名字映射                                                    |
| `packages/impl/modules/private_native.cppm`            | `NativeAdapt` 与 native-kind 辅助                               |
| `packages/impl/modules/private_extractor.cppm`         | Clang AST extractor                                             |
| `packages/impl/modules/private_thunks.cppm`            | thunk emitter                                                   |
| `packages/impl/src/`                                   | 它们的实现                                                      |
| `packages/macros/include/SKL/AMC/`                     | 宏接口（`Macros.h`、`ErrorMacros.h`、`OwnerLayoutMacros.h` 等） |
| `packages/core/include/SKL/AMC/Private/Support/File.h` | 文件辅助；定义在普通 TU，所以保持文本包含                       |
| `packages/cli/modules/private_commandline.cppm`        | CLI 解析入口，不导出                                            |
| `CodeIn/`                                              | 运行时加载的静态模板（`Cpp/Prologue.hpp`、`Rust/MetaData.rs`）  |

规则：

- 命名模块自有类型的私有头是 `skl.amc.impl` 的分区；`skl.amc.impl` 重新导出这些分区，一次 `import skl.amc.impl;` 就能拿到全部。
- 分区的 include 留在全局模块片段；导入分区的单元要自己重新包含它需要的第三方头。
- 宏放在 `amc.macros`，在全局模块片段里文本包含：宏不跨模块边界。
- CodeIn 保存稳定骨架；动态循环和条件仍留在 C++。
- `packages/extern` 是 LLVM/Clang、toml++ 与 ABIX 共享库的唯一适配层。

## 依赖规则

允许：

```text
Frontend ──► IR
Pass     ──► IR + Diagnostics
Backend  ──► IR + Diagnostics
Compilation ──► Frontend + Pass + Backend + IR
Interfaces  ──► Compilation
```

禁止：

- IR 不得包含源语言解析器、Clang AST 或 Backend。
- Frontend 不得包含 Backend，也不得直接调用 Backend。
- Backend 不得包含 Clang AST，也不得解析源码。
- CLI/MCP/LSP/SDK 不得自行实现 configure/frontend/pass/backend 流程。
- Pass 不得依赖特定 Backend。
- 任何模块不得绕过 Diagnostics 直接吞掉可恢复错误。

## 数据流与所有权

```text
Request
  │
  ▼
Frontend ──► IR（由 Compilation 拥有）
  │
  ▼
Pass Pipeline（修改工作副本）
  │
  ▼
Backend（借用已验证 IR，生成 artifacts）
  │
  ▼
Result + Diagnostics
```

- Compilation Session 拥有 IR 和所有工作副本。
- Pass 可以修改 IR，但返回 `true` 时必须保持 IR 有效。
- Backend 接收 `const IR*`，不得修改。
- Diagnostics 是跨模块唯一的可恢复错误通道。
- C++ 异常不得跨越模块边界。

## A0 契约头文件

| 头文件                                                          | 契约                                       |
| --------------------------------------------------------------- | ------------------------------------------ |
| `packages/core/modules/core_model.cppm`                         | `amc::ir::Module`、schema version          |
| `packages/core/modules/core_diagnostics.cppm`                   | `Diagnostic`、`Severity`、`DiagnosticList` |
| `packages/frontend/modules/frontend_frontend_api.cppm`          | `Request`、`Result`、`Frontend`            |
| `packages/pass/modules/pass_pass_api.cppm`                      | `Context`、`Pass`、`Pipeline`              |
| `packages/backend/modules/backend_backend_api.cppm`             | `Artifact`、`Request`、`Result`、`Backend` |
| `packages/compilation/modules/compilation_compilation_api.cppm` | `Request`、`Result`、`Compiler`            |

A0 的 `ir::Module` 暂时聚合现有 ABI 模块和 Semantic Model，等 A2 再合并数据布局。

## IR 职责

IR 必须区分：

- 逻辑类型（例如扩展浮点）；
- 物理表示（IEEE binary64、x87 extended、PPC double-double）；
- ABI 映射（size、alignment、register class、calling convention）。

IR 还承载 Type/Interface/Method Identity、所有权、生命周期、错误契约、版本、能力和元数据。IR schema version 与运行时 ABI version 独立。

## A4 进度

- `ExportSpec`、`parse_exports`、`apply_target_and_layout` 已迁入 `Compilation/Config`
- Provider manifest/IPC/dispatch/generate 已迁入 `Compilation/Provider`
- build pipeline 已迁入 `Compilation/Build`；`.abix.meta` 输出迁入 `Compilation/Meta`
- CLI 共享格式化/诊断 helper 迁入 `CLI/Support`；CLI.h 不再把 IR 拖进接口层
- 未登记禁止边为 0，allowlist 为空

## 兼容转发头

A1 在 provider 迁移期间使用过显式标记的转发头。现在所有 provider 都直接包含目标头文件，**已无兼容转发头**。

未来如再引入转发头，必须带 `AMC_COMPAT_FORWARD` 标记、写明目标头文件，并在 `tools/check_module_boundaries.py` 报告没有 include 用户后删除。

使用：

```bash
python3 tools/check_module_boundaries.py            # report-only
python3 tools/check_module_boundaries.py --strict   # 未登记禁止边失败
python3 tools/check_module_boundaries.py --contracts-only
```

临时例外记录在 `tools/module_boundary_allowlist.txt`，每行格式为 `file|from|to|until|reason`。`until` 指定移除该边的阶段；过期条目会在报告中提示，避免 allowlist 腐化。`--strict` 接受已登记例外，只对未登记的禁止边失败。

当前例外：无。allowlist 文件刻意保持为空。

CTest 同时运行 `--contracts-only` 和 `--strict`：`amc-boundary-contracts`、`amc-boundary-edges`。

## M4 进度

- `IR/Lowering.h` 定义 `AbiTypeId` / `AbiFunctionId`、lowered type/function/ ownership/template 记录和 `LoweringResult` 契约
- `Pass/Lowering` 把语义类型、函数、继承、字段、所有权和已实例化模板链接到 ABI 实体
- `ir::Module` 携带 lowering 结果；`amc-lowering-test` 覆盖映射、直接 `abi_type` / `abi_signature` 链接、缺失/歧义实体、strict 模式和 lowering JSON 往返
- C++ frontend 把每个 ABI type/function 同步进语义模型并写入直接链接；`Semantic/Sync` 可供其他 frontend 复用
- `Semantic/Serialize` 支持读写 sidecar，包含 records、functions、ownership 和 ABI 链接
- `Compilation/Build` 读取 sidecar、补齐缺失链接、运行 `pass::lower`，在符号投影后写出 `<artifact>.lowering`
- Backend 加载可选的 lowering sidecar，消费 lowered type/function 索引和所有权契约，不再按名称重新推导

## M5 进度

- `[[expose]]` 记录显式的 `semantic::ExposedType` / `ExposedMethod` 契约（handle 类型、create/destroy thunk、方法 thunk 签名），semantic sidecar 可读写
- `Pass/Lowering` 把 exposed 契约 lowering 成 `LoweredExposedType`，随 `<artifact>.lowering` 传给每个 backend
- Rust 从 lowering 契约投影带类型方法的 `Owned<T>` wrapper
- C++ 投影 move-only RAII `<Type>Handle`，包含工厂、类型化方法和 thunk 的 C linkage 声明
- Zig 投影 `<Type>Handle`（create/deinit/类型化方法），并对 `type_opaque` 记录输出 opaque blob，不再泄露私有字段
- Rust / C++ / Zig 把声明的错误边界投影为类型化结果（`Result<T, E>` / `AmcResult(T, E)`），而不是裸状态码
- Rust / Zig 还会生成类型化接口能力契约（identity、version、slot、签名）； C++ 已有 `k<Name>Interface` / `<Name>Traits`
- Rust / Zig 生成 typed interface proxy，在 bind 阶段校验 interface id、version、 slot 和 signature；C++ 使用 ABIX proxy runtime
- 生成的 proxy 携带 `InterfaceLease`/`lease`，在 drop/deinit 时释放调用方持有的模块 lease
- interop 测试用同一原生库在 C++/Rust/Zig 中绑定同一 handle-shaped interface，并拒绝 stale version/signature 契约
- registry consumer 覆盖 module lease / begin_unload / wait_for_idle 生命周期；`tests/interop/m7/` 是独立 same-library/same-contract L3 fixture，并覆盖 target / stale lowering / 跨 artifact interface 版本 / 编译期 layout 拒绝
- `Verify` 会比较 interface contract，跨 artifact 的版本/slot/签名变化会报告为契约漂移
- 若 lowering sidecar 引用了 artifact 中不存在的 TypeID 或签名，生成阶段直接失败，不再投影过期数据
- `tests/interop/expose_test.py` 用同一 exposed 契约和类型化 Result wrapper 运行 Rust、C++、Zig 消费者；thunk 名称全部通过签名解析，不解析符号拼写
- 能力发现范围与 stale sidecar 失败策略记录在 `docs/amc/capability-discovery.md`

## M6 进度

- EPCD 0.1 成为必需的 Core 依赖；构建支持已安装包或仓库内 checkout，并在可用时链接 `EPCD::Interface` 完成注册
- `SKL/AMC/Error.h` 定义稳定的 `AMCErr` 静态域、`from_std_errc`、`error_message` 和幂等 `register_errors`
- `amc::Error` 携带 `skl::epcd::Error`；`abix.error/1` 增加可选 `domain` / `value`，旧字段保持稳定
- `[[error]]` v2 强制 domain、支持 `GenericCondition` 和 `return_field`；`[[error-set]]` / `[[error-set.code]]` 完成校验、序列化与稳定错误码表
- Rust / C++ / Zig 从命名错误集生成稳定数值、名称和通用条件；typed Result 在存在 error-set 时使用命名类型，未知码按数字保留
- interop 测试覆盖三语言的命名错误集投影与 typed Result 行为

## 当前 → 目标映射

| 项目                                    | 目标                                                   | 状态           |
| --------------------------------------- | ------------------------------------------------------ | -------------- |
| `Core/Core.h`（`ABIModule`）            | `IR/` ABI view                                         | 未迁移         |
| `Semantic/*`                            | `IR/` semantic view                                    | 未迁移         |
| `Lang/C++/Frontend.cpp`                 | `Frontend/Cpp/`                                        | 已迁移         |
| `Lang/C++/Backend.cpp`                  | `Backend/Cpp/`                                         | 已迁移         |
| `Lang/Rust/*`                           | `Frontend/Rust/` + `Backend/Rust/`                     | 已迁移         |
| `Lang/Zig/*`                            | `Backend/Zig/`                                         | 已迁移         |
| `CLI/*`                                 | `Interfaces/CLI/` + `Compilation/`                     | 未迁移         |
| `Tool/MCP/*`                            | `Interfaces/MCP/`                                      | 未迁移         |
| `Core/Verify.*`                         | `IR/Verify`（类型/策略）+ `Pass/Compatibility`（Pass） | 已迁移（A5.7） |
| `Core/Error.*`                          | `Diagnostics/Error`                                    | 已迁移（A5.1） |
| `Core/Cache.*`                          | `Compilation/Cache`                                    | 已迁移（A5.2） |
| `Core/Metadata.*`、`Core/Materialize.*` | `Artifact/`                                            | 已迁移（A5.3） |
| `Core/ELF.*`、`Core/Symbol.*`           | `Platform/`                                            | 已迁移（A5.4） |
| `Core/Query.*`、`Core/Context.*`        | `Query/`                                               | 已迁移（A5.5） |
| `Core/Json.*`                           | `Support/Json`                                         | 已迁移（A5.6） |
| `Core/Lua.*`                            | `Backend/Lua/Lua`                                      | 已迁移（A6）   |
| `Core/Condition.*`                      | `IR/Condition`                                         | 已迁移（A5.8） |
| `Tool/Dump/*`                           | `Interfaces/CLI` 或 `Query/`                           | 未迁移         |

## A2/A3 进度

- `IR/Artifact` 把 `.abix` + 可选 `.semantic` / `.lowering` 加载为一个 `ir::Module`；backend 统一使用该边界，不再重复 sidecar 路径
- `Pass/Artifact` 校验 IR schema 与 sidecar 元数据；`Pass/Semantic` 校验语义引用；`Pass/Verify` 负责 ABI 与只读 lowering 引用校验；`Pass/Compatibility` 包装契约漂移；`Pass/TypeMapping` 负责映射报告；`Pass/Pipeline` 组合 artifact/semantic/ABI 校验 + lowering + lowering 校验，并支持选择 Pass/strict 选项
- `Compilation/Build` 运行标准 Pass pipeline；`amc verify`、`amc diff`、`amc compatibility` 使用 Pass 入口
- A3.5 策略门面：`IR/Compatibility` 与 `IR/TypeMapping` 命名比较/映射策略；`Pass/*` 增加诊断与 strict 行为，`Query/Compatibility` 复用同一策略，且不引入 Query -> Pass 边
- `Diagnostics` 负责聚合（`Summary`）、文本渲染和 `amc.diagnostics/1` JSON schema；`Diagnostics/Verify` 把 `VerifyResult` 漂移转换为统一诊断模型，`amc verify --format diagnostics-json` 输出该 schema
- A2/A3.5 收口：A5 物理拆分与当前 Pass 基线已经就位；`amc-pass-perf-bench` 及其他性能套件记录在[基准测试](../bench/README_ZH.md)，包括 4x 输入扩展门槛

## A5 进度

- A5.1 Diagnostics：`Core/Error.*` → `Diagnostics/Error.*`；AMC 错误呈现与诊断 schema 同属 Diagnostics，错误身份仍由 EPCD 提供
- A5.2 Cache：`Core/Cache.*` → `Compilation/Cache.*`；实现从 `libabix-tools` 移入 `amc-compilation`，`amc-core-test` 为缓存用例链接 `amc-compilation`
- A5.3 Artifact：`Core/Metadata.*`、`Core/Materialize.*` → `Artifact/Metadata.*`、`Artifact/Materialize.*`；`libabix-metadata` 作为 artifact 库保留 region/materialization 实现
- A5.4 Platform：`Core/ELF.*`、`Core/Symbol.*` → `Platform/ELF.*`、`Platform/Symbol.*`；新增 `amc-platform` 静态库（`AMC::platform`），负责 ELF/Mach-O/PE section 访问与 build-id/symbol-store 辅助
- 边界工具现在识别 `Artifact`、`Platform`、`Query`、`Interfaces`、`Support` 头文件；Backend/Compilation/Query 可消费 Artifact，Query/Artifact 可消费 Platform，未添加兼容转发头
- A5.5 Query：`Core/Query.*`、`Core/Context.*` → `Query/Query.*`、`Query/Context.*`；CLI 编译命令中未使用的 Query/Context include 已清理
- A5.6 Support：`Core/Json.*` → `Support/Json.*`；JSON wrapper 仍位于 `libabix-format`，边界扫描器现在识别 `Support/` 源路径和头文件
- A5.7 Verify：`Core/Verify.*` → `IR/Verify.*`；`VerifyResult`/`ChangeKind` 留在 IR 策略层，`Pass/Compatibility` 继续负责诊断
- A5.8 Condition：`Core/Condition.*` → `IR/Condition.*`，冻结的错误边界枚举与 ABI 模型放在一起
- Core 剩余项是 ABI 模型本身（`Core.h`/`Core.cpp`）、`Adapter` 与 `Lua`，不属于 A5 基础设施切片

## A6 进度

- A6.0/A6.4：`Aue/README.md` 记录 Lua VM / ABIX Contract / Native Execution 三层、L0/L1/L2 降级规则，以及 conformance/benchmark 入口
- A6.1：L1 在注册时一次性预构建 name -> entry 索引；冷派发从线性扫描变为单次 table lookup
- A6.2：Lua generator 输出 record/field descriptor；record metatable 提供直接 `__index`/`__newindex` 访问，显式映射 ABI 宽度/类型，并拒绝不支持的写入
- A6.3：type metatable 安装默认 `__gc` hook；`register_type_destroy` 用原生 destructor 覆盖。demo `Counter` 维护 live count，conformance 释放临时对象并执行 `collectgarbage`，验证 destructor 在 userdata 释放前运行
- `Core/Lua.*` 迁移到 `Backend/Lua/Lua.*`，generator 归入 Backend，未新增边界边
- A6.4：`Aue/standalone/CMakeLists.txt` 提供不依赖 AMC driver 的 conformance/benchmark 入口，安装 `bin/abix-conformance`、`bin/abix-bench` 与 `share/aue/*`，并通过 `cpack` 生成版本化 `Aue-<version>-<system>.tar.gz`；已用安装后的 ABIX runtime 验证
- A6.5：`-DAUE_ENABLE_L2=ON` 构建 opt-in 的 L2 native-dispatch prototype。它使用 C 侧开放寻址 contract index，不做 memoization；这是研究原型，不是 Lua VM patch。默认构建仍只提供 L0/L1
- A6.6：field descriptor 现在区分 scalar、pointer、record、array、opaque。 record/array 字段返回非拥有 view，通过 Lua uservalue 1 保持 parent 存活； array 元素访问使用 `type_index` 或 `element_kind`/`element_size`，不支持的写入会明确拒绝

## A1 进度

- `Lang/C++/Frontend.cpp` → `Frontend/Cpp/Frontend.cpp`
- `Lang/C++/Backend.cpp` → `Backend/Cpp/Backend.cpp`
- `Lang/Rust/Frontend.cpp` → `Frontend/Rust/Frontend.cpp`
- `Lang/Rust/Backend.cpp` → `Backend/Rust/Backend.cpp`
- `Lang/Zig/Backend.cpp` → `Backend/Zig/Backend.cpp`
- 所有 provider 已直接包含目标头文件，兼容转发头已删除
- 扫描当前未列出任何未登记禁止边；只剩 3 条 CLI -> IR 的 A4 例外
- `amc-boundary-contracts` 与 `amc-boundary-edges` 已加入 CTest

## 迁移规则

1. 同一步不同时搬目录和改行为。
2. 先冻结契约头文件，再迁移第一个实现。
3. 迁移期间保留兼容转发头文件。
4. 每一步都必须保持 `ctest` 和 interop 测试通过。
5. 模块只能新增允许方向上的依赖。
6. 新代码必须使用 A0 契约头文件，不能跨模块直接依赖实现。

## A0 验收

- [x] 六个模块职责和支撑模块已文档化。
- [x] 依赖方向和禁止边已文档化。
- [x] 数据流、所有权和诊断规则已文档化。
- [x] 边界头文件存在并可编译。
- [x] `amc-boundary-test` 覆盖契约类型和 Pass 顺序。
- [x] 已有 report-only 依赖扫描和 A0 契约头 gate。
- [x] `--strict` 边 gate 通过，并保留有记录的 A4 例外。
- [x] A1 已将现有 include 迁移到契约头文件后面。

## A1 入口条件

- 契约头文件被接受为模块公共表面。
- Frontend/Backend 拆分有文件级迁移映射。
- 依赖检查能以 report-only 模式扫描当前代码树（已完成）。
- 任何 A0 契约头文件都不包含 Clang AST、Backend 或 Interface 层。
