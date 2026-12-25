# 变更记录

## 未发布 — v0.6.0

### 新增

- 分发打包与插件清单对齐：`tools/pack.py` 现在以 `mcpp pack --all-programs` 打包，使 provider 成员同时包含 `amc-cpp`、`amc-rust` 与 `amc-zig`，并把 `providers.toml` 以 `amc-providers.toml` 复制到 bundle 根 wrapper 与 `bin/amc` 同目录（缺少时打包后的 `amc` 在非 C++ 语言上会报 `provider closed the response stream`）。本地打出的 0.7.0 `amc-only` tarball 已用于构建 `mcpp-plugins` 的 `amc-consumer`、`amc-module-consumer`、`amc-wasm-consumer` fixtures 与 `all-rules-compile`；插件托管模式生成的 manifest 改为 AMC 0.7 的 `[[expose]]`（含 `output`）而非 `[[import]]`/`[[export]]`，同时仍可读取旧表用于规划。
- 来自 `mcpp-plugins#82` 审评的 C++ 消费者交付面：`[[adapt]]` 返回槽位现支持由消费者释放的 owned 拷贝（`std::string`/`std::string_view` → `abix_owned_str8` 或 8 位 `abix_owned_text_<enc>`，`std::vector<T>` → `abix_owned_span_<T>`）：源内 `[[amc(adapt, returns = "...")]]` 标记与 target 为 owned 类型的模块级 `[[adapt]]` 条目作用于返回槽位，借用 target 继续映射参数；生成的 thunk 在堆上分配值并填充含 destroy 入口的 `view`/`owner` 封装，借用视图返回 target 会被拒绝。`[options].exception_barrier = "fallback"` 为 C++ thunk（含构造/析构与方法）加 `try`/`catch`，返回 `int` 状态并追加 `R *out` 与 `abix_str8 *error` 参数（线程内 UTF-8 消息，状态 0/1/2），同时保留 `abix_result_*` typed error 契约不变。`amc generate -l cpp` 现在额外写出 `amc_class_projection.cppm`（`skl.amc.generated.<package>.classes`），在 C ABI thunk 之上保留生产者的类形状与标准库方法签名；启用 fallback 屏障时转换 owned/标准类型并把错误重新抛出为 `std::runtime_error(message)`。由 `interop/free_expose_test.py` 与新增的 `interop/class_projection_test.py` 覆盖（源码头与二进制投影消费者行为一致、异常、owned 返回值及 fallback C ABI 签名）。
- 运行时 loader 集成、插件元数据嵌入与热重载（F3）：`SKL/AMC/Metadata/CAPI.h` / `libmetadata_capi` 现在可按 128-bit TypeID 或规范名查类型/布局（`amc_metadata_lookup_type`、`amc_metadata_lookup_type_by_name`、`amc_metadata_verify_type`，区分 `AMC_METADATA_LAYOUT_MISMATCH` / `AMBIGUOUS` / `NO_NAMES`），并提供基于 ABIX loader 的动态加载接口（`amc_library_open`、`close`、`reload`、`lookup_export`、`resolve_symbol`、`metadata`；链接 `skl.abix.loader-capi`，校验 metadata 与 loader API 版本，加载前验证内嵌 Metadata Region，按 signature hash + 规范名查表并经 ABIX loader 返回可调用符号指针）。`amc_library_reload` 支持 POSIX 原子 rename 热重载：先验证新 metadata，损坏或不匹配镜像保持旧镜像与旧 metadata 可用，成功后重新映射新原生镜像。`amc plugin manifest` 现在在 `abix_plugin_query` 之外把插件的 ABIX Metadata Region（含 C ABI export table v1）嵌入平台 metadata section，使发布的插件自带元数据表。新增 `interop/runtime_test.py`：构建带 `[plugin]`/`[[requires]]` 的 C++ 源内标记者插件，以 strict C11 编译生成的 manifest 并与 bridge 链接成共享库，验证类型/布局/导出查表、`abix_plugin_query` 解析、热重载到新实现、失败重载回滚与 API 版本门禁；`plugin_manifest_test.cpp` 增加嵌入 region 断言。单入口 canonical dispatcher 评估写入 `docs/architecture/canonical-dispatcher*.md`（原生默认保持逐导出 wrapper + `amc_library_*`；dispatcher 为未来 opt-in；WASM bridge 继续承担托管语言/沙箱 guest）；`docs/amc/metadata-capi.md` 同步记录新 C ABI。
- Rust 源内属性布局/元数据校验与未注解 crate 策略（F2）：`generated/abix/bridge.rs` 现会追加源内属性元数据表（`AMC_EXPECTED_TYPES`、`AMC_REFLECTED_TYPES`、`AMC_FUNCTIONS`）及由 `.abix` 事实生成的逐 record 编译期断言（`core::mem::size_of`、`align_of`、`offset_of!`）；Rust 布局漂移会使编译以 `AMC layout mismatch` 失败。带源内标记的函数使用 `&str`/`Vec` 时可通过显式 `[[adapt]]` 契约 lowering；未声明 `[[contract]]`/`[[adapt]]` lowering 的容器仍 fail-closed。未注解 crate 经评估继续采用 stable AMC 源码前端 + 显式 `files`/`symbols` 选择 + 可选 `amc-rustc-helper`（不使用 nightly `rustdoc` JSON 或 `rustc_driver`），结论写入 `docs/architecture/rust-adapter*.md`；`providers/rust/unannotated_test.py` 验证未注解 crate 的构建/投影/运行，`source_attrs_test.py` 覆盖布局断言、漂移拒绝以及容器显式/缺失 lowering。
- Zig 源内注释标注与生成 bridge（F1）：声明上方的 `// @amc(expose)` 与 `// @abix(expose, name = "...")` 行注释可自动登记类型/函数，无需 `[[expose]].symbols` 或 `[[zig.bring]]` 条目（源内标记覆盖同名 TOML `[[zig.bring]]`、与 TOML `symbols` 合并，并写入 `.attrs.toml`/`.abix.meta` provenance；存在标记时未标记声明不导出）。带标记的普通 `pub fn` 在生成的 `generated/abix/bridge.zig` 中生成 `export fn <symbol>(...) callconv(.c)` wrapper（默认 `abix_<name>`，可用 `@abix(expose, name = "...")` 覆盖）；已有 `export fn`/`extern fn` 直接选中不生成 wrapper。带标记的 `extern struct`/`packed struct`/union/enum/opaque/alias 登记为 ABI 类型；带标记普通 `struct` 在 AMC 阶段带位置诊断 fail-closed（跨 C ABI 应使用 `extern struct`/`packed struct`）。生成的 bridge 包含集中式 comptime 注册表：由 `.abix` 生成的期望表与 `@typeInfo`/`@sizeOf`/`@alignOf`/`@offsetOf`/`@FieldType` 反射辅助和断言，校验类型大小/对齐、字段名/类型/偏移以及函数参数/返回签名；`.abix` 与 Zig 事实不一致时 Zig 编译以 `AMC ... mismatch` 失败。bridge 以 Zig 模块名 `amc_src_N` 导入源文件，AMC 同时生成 `generated/abix/build.zig`（`addModule`/`addLibrary`），项目根 `build.zig` 导入后自动绑定源模块。契约注释 `// @abix(owned|contract|error|error-set|interface|implements, ...)` 使用共享 sidecar 写出器（字符串/整数/布尔/数组/标量表数组，含 `error-set` `codes`），走源优先合并、签名交叉校验与 `.abix.meta` provenance，并覆盖同名 TOML 条目；带契约标注的普通函数还必须带 `@amc(expose)`。未知标注种类/参数、非 `pub` 声明、孤立标记以及类型上的 `name` 都会以 `file:line:column` 诊断 fail-closed。由 `providers/zig/annotations_test.py` 覆盖（35 项：标记/契约选择、TOML 覆盖/合并、provenance、生成 bridge/build helper 编译、布局漂移编译失败、C++/Rust 消费者调用与负例诊断）。
- C++ source-marker 端到端消费者与运行时 C ABI 导出查表：`interop/consumers_test.py` 构建不手写 `extern "C"` 的 C++ 生产者（`[[amc(expose)]]` + `[[abix(expose, name = "...")]]`），把标准 `generated/abix/bridge.cpp` + `metadata.c` 编译链接成共享库，并用同一份 `.abix` 生成、编译、运行 C++（导入生成的 C++ 投影模块）、Rust、Zig 消费者；各消费者在运行时调用 `producer_add`、`producer_point_sum`、`producer_scale`。Rust/Zig 投影现在只暴露 C ABI 入口（`function.symbol` 为空或等于 `function.name`），过滤保留 C++ mangled 链接符号的源函数（Rust safe facade 与 Zig 编译期签名检查同步过滤）。新增 `skl.amc.metadata-capi` 包与 LLVM-free C 头 `SKL/AMC/Metadata/CAPI.h`：`amc_metadata_open` 打开 `.abix` 或内嵌 Metadata Region 的二进制（ELF/Mach-O/PE），`amc_metadata_open_region` 打开原始 region 字节，`amc_metadata_lookup_export` 按 128-bit signature hash + 可选规范名解析导出并区分 OK/NOT_FOUND/AMBIGUOUS/NO_NAMES，返回 `hash_candidates`/`full_matches` 与原生 symbol。测试中的运行时消费者对 `.abix` 与库内嵌 region 按 hash 查表，经 `dlopen`/`dlsym` 调用返回 symbol，并覆盖错误规范名碰撞、raw region 与 no-names 路径。`build_metadata_region` 在显式 symbol 表为空时改用 effective symbol 表（core 新增 `effective_symbols` API），使生成的 `metadata.c` region 带有 C ABI export table 所需的 symbol 绑定。`tools/check_capi_header.py` 同时把 plugin 与 metadata C 头作为 C11/C++17 编译检查；文档见 `docs/amc/metadata-capi.md`，CI 增加该端到端测试。
- TOML 命名对齐与 C++ 消费端 `bring` 导入：旧 TOML 表按源码属性语义重命名——`[[import]]` → `[[expose]]`（`output` 从被删除的 `[[export]]` 移入），旧 `[[expose]]` 类型能力 → `[[bring]]`，`[[cpp.expose]]`/`[[rust.expose]]`/`[[zig.expose]]` → `[[cpp.bring]]`/`[[rust.bring]]`/`[[zig.bring]]`；旧键给出迁移诊断。新增 `[[bring]] artifact = "..."`（字符串或数组）指定消费端导入目标 `.abix`，`[options].allow_bring_expose_conflict` 控制源码标记冲突（开启时 warning 且以 `expose` 为准），`[default].encoding` 作为默认字符串编码。C++ 消费端可用 `[[amc(bring)]]` 或空声明 `[[abix(bring, ...)]];`；AMC 按 name/symbol/签名/layout 匹配目标 `.abix`，接受仅有目标 layout 的前向声明，生成配对的 `generated/abix/bring.hpp` + `bring.cpp`（`.cppm` 输入则生成模块名 `skl.amc.generated.<输入模块名>` 的 `bring.cppm`），生成 `static_assert` 布局/签名校验，并在链接期调用目标原生符号；显式 `[[abix(bring, ...)]]` 支持 `name`、`symbol`、`params`、`returns`、`size`、`align`。字符串/span 参数支持导入侧边界适配（目标 `.abix` 类型 > `[[adapt]]` > `[default].encoding`）。`amc generate -l cpp` 新增 `-p/--provider full|iwyu`；`iwyu`（配合 `-c consumer.abic.toml`）只投影显式 `bring` 标记的声明且不自动补齐依赖类型，Rust/Zig 报错。由 `interop/bring_test.py` 覆盖（49 项：声明/空声明导入、运行时 wrapper 调用、前向声明、含 `[default].encoding` 在内的字符串/span 边界适配、冲突、layout/签名校验、模块接口、`-p iwyu`、迁移诊断）。
- Rust 源内契约属性 `#[abix(owned|contract|error|error-set|interface|implements)]`：Rust 前端 token parser 识别与 C++ 相同的契约种类和参数形式（字符串、整数、布尔、字符串数组以及 `error-set` `codes` 的标量表数组；`error_set` 可作为别名；连字符写法 `error-set` 会被正确合并为一个种类）。属性由共享 sidecar 写出器（`packages/frontend/src/source_attributes.cpp`，现由两个前端共用）校验并写入 `.attrs.toml`，因此 compilation 阶段复用与 C++ 相同的源优先合并、签名交叉校验与 `.abix.meta` `[[config_source]]` provenance。类型上的 `#[abix(...)]` 同样由 `amc-rust-macros` proc-macro 注入 `#[repr(C)]`，源内 `owned`/`contract` 也参与 Rust 前端自身的 auto Box thunk 与 owned 契约合成。字段/参数上的契约属性、参数类型错误和未知参数都会以 `file:line:column` 诊断 fail-closed。由 `providers/rust/source_attrs_test.py` 覆盖（Rust 契约投影与 TOML 覆盖检查）。
- Rust 源内属性 `#[amc(expose)]` 与 `#[abix(expose, name = "...")]`：Rust 前端 token parser 现在识别自由函数与 `struct`/`enum`/`union` 定义上的这些属性。`#[amc(expose)]` 无需 `[[import]].symbols` 或 `[[rust.expose]]` 即可选中带标记类型/函数；类型定义上它视为 `#[repr(C)]` 布局并配合新的无外部依赖 `tools/amc-rust-macros` proc-macro crate 注入 `#[repr(C)]`，自由函数上则选中生成的 `extern "C"` wrapper（复用现有 `[[adapt]]` / owned `Box` / `[[contract]]` 处理和标准 `generated/abix/bridge.rs` 输出）。`#[abix(expose, name = "...")]` 可为自由函数指定 C ABI 入口名（合法 C 标识符、导出间唯一、仅自由函数），可单独使用，并覆盖同名 TOML `[[rust.expose]]` 条目（包括其 `as`）。非法/重名、给 `#[amc(expose)]` 传参、字段/参数上的标记、带 receiver 的方法以及未知属性种类都会以 `file:line:column` 诊断 fail-closed。源内标记输出 `[[source_origin]]`，并在 `.abix.meta` 中记录为 `origin = "source"` 的 `[[config_source]]` 条目；未覆盖的 TOML 条目保留 `toml`。由 `providers/rust/source_attrs_test.py` 覆盖（27 项，含 rustc 编译宏 crate + 夹具 + bridge 及 ctypes 调用）；Python 测试 runner 现在同时暂存 `amc-dump`/`amc-mcp`。
- C++ `[[abix(expose, name = "symbol")]]` ABI 入口命名、配置来源记录与覆盖后交叉校验：自由函数的 ABI 入口名从 `[[amc(expose, as = ...)]]` 迁移到 `[[abix(expose, name = ...)]]`（`name` 可选，必须是合法 C 标识符且在导出函数间唯一；`[[amc(expose)]]` 不再接受参数，旧 `as` 写法给出迁移提示并 fail-closed；`[[abix(expose)]]` 仍仅支持自由函数）。来源信息写入 `.attrs.toml` sidecar 的 `[[source_origin]]`，并在 `.abix.meta` 中记录为 `[[config_source]]` 条目（`table`、`identity`、`origin = "source" | "toml"`、可选 `attribute`/`value` 及源 `file`/`line`/`column`）；被覆盖的 TOML 条目只记为 source，未覆盖的 TOML 条目保留 `toml`。源优先合并后 resolver 会交叉校验 `[[owned]]` create/destroy 签名与 owned handle、`[[contract]]` owned-release 签名与返回类型，拒绝未知所有权模式，并对所有 `[[implements]]` 绑定（含本地接口）做接口方法签名校验；源内 `[[ignore]]` 也合入生效配置。由 `free_expose_test.py` 覆盖（101 项）。
- C++ 源内 `[[amc(adapt, param = "name"|index, target = "abix_...")]]`：函数/方法级参数槽位适配，target 使用完整 ABIX-STD 边界类型作为唯一拼写（`abix_str8/16/32`、已知的 `abix_text_<encoding>`、`abix_span_<element>`），不再冗余 `native`/`element`/`encoding`/`owned` 字段。槽位映射仅作用于所附着声明，并按参数槽位覆盖模块级 TOML `[[adapt]]` 默认，不影响未标记声明；同一 native 类型可在不同函数或同一函数不同参数上映射到不同 target。返回值槽位显式拒绝，待 owned 返回值视图设计后再开放。`NativeAdapt` 改为按函数签名与参数槽位记录，不再按 native 类型全局查找；模块化适配 thunk 会 import `skl.abix.std` 并在字符串边界记录下包含 `SKL/ABIX/CABI/STD/String.h`。测试 runner 的 module flags 也补齐兄弟分区 PCM 并优先使用当前 checkout 的编译 flags。由 `free_expose_test.py` 覆盖（84 项，含源覆盖/默认签名检查、成员方法适配、thunk 编译以及 GBK string-view 运行时调用）。
- C++ `[[amc(ignore)]]` 源内标记与精确属性诊断：`[[amc(ignore)]]`（可选 `reason = "..."`）会选中声明并像 TOML `[[ignore]]` 一样显式接受不支持的构造（union/packed 等）；未标记构造仍 fail-closed，匹配不到任何构造的 ignore 标记会像 TOML 条目一样警告。源属性诊断改为指向属性自身的 `file:line:column` 而非声明名；不支持构造的去重键包含原因，避免同一声明上的属性错误被构造诊断遮蔽。由 `free_expose_test.py` 覆盖（84 项）。
- C++ `[[amc(expose)]]` 类型能力与 `as`：在成员函数与构造函数上标记会为所属类型合成 opaque-handle `[[expose]]` 能力（`abix_<Type>_create/_destroy/_<method>`；已标记构造函数提供 create 参数拼写，同一类型标记多个构造函数报错，未标记成员不导出），并覆盖同类型匹配的 TOML `[[expose]]`。仅标记 record 仍是普通数据 record；成员标记可在 record 标记有无时使用。自由函数的 ABI 入口命名已迁移到 `[[abix(expose, name = "...")]]`（见上）；未知 `[[amc(expose)]]` 参数 fail-closed。模块化类型 thunk 改为 import `skl.abix.interface` 与 `skl.abix.conf` 并直接定义 `abix_module_query`，不再依赖宏头文件。由 `free_expose_test.py` 覆盖（84 项，含通过 C++ consumer 运行生成的 handle thunks）。
- macOS C++ 前端目标兼容与跨平台测试 runner：`same_cxx_abi` 将 `darwin` 与 `macosx` 视为同一 Darwin OS，使 host triple `arm64-apple-darwin...` 与 Clang 规范化报告的 `arm64-apple-macosx...` 匹配，不再拒绝所有 macOS 构建。Python 测试 runner 从 registry 路径（`ABIX-<version>`）读取 ABIX 编译 flags，并传递平台目标/运行库 flags（`-mmacosx-version-min`；macOS 上不传 `-stdlib=libstdc++`）；C++ 投影断言同时接受 `int64_t` 的 `long` 与 `long long` 拼写。已在 Apple Silicon macOS 验证：`mcpp build --workspace` 与 `free_expose_test.py`（57/57）通过，包含 Mach-O `__DATA,__abix_metadata` 嵌入与 `amc metadata --from-elf` 校验。生成的 `metadata.c` 的 MSVC/PE 分支已在 Windows 单独验证（MSVC 编译/链接进 `.abix` section，`amc metadata --from-elf --verify` 通过）。
- 标准 `generated/abix/` 桥接布局：未显式配置 `[thunks].output` 的构建把 C++ bridge 写到 `generated/abix/bridge.cpp`（Rust wrapper 写到 `generated/abix/bridge.rs`；头文件按桥接目录相对包含），并生成 `metadata.c`（嵌入 ABIX Metadata Region 的 C 翻译单元，含 `.abix.metadata`/`__DATA,__abix_metadata`/PE `.abix` section 属性）、`manifest.json`（`amc.bridge/1`：package、语言、bridge 路径、每个 export 的 artifact/metadata/符号）以及每个导出 `.abix` 的逐字节副本。单 export 使用 `metadata.c`/`amc_metadata_region`；多 export 使用 `metadata_<stem>.c`/`amc_metadata_region_<stem>`。把 `metadata.c` 按 C 编译并链接进生产者（对象即 `metadata_table.o`）后，`amc metadata --from-elf` 可从二进制解析契约。显式 `[thunks].output` 保留旧的单文件行为，不生成标准布局。由 `free_expose_test.py` 覆盖（84 项，含编译 `bridge.cpp` + `metadata.c`、嵌入 region 并从二进制解析导出）。
- C++ `[[abix(error-set)]]` 内联 code 表：源属性解析器新增标量表数组支持，`error-set` 可写 `codes = [{ name = "...", value = 1, condition = "..." }]`（每个 code 的 `condition` 可选）。codes 输出为与 TOML resolver 相同的 `code` 表数组；非正值与非法表以 `file:line:column` 诊断 fail-closed。TOML `[[error-set]]` 同样接受内联 `code = [...]`。由 `free_expose_test.py` 覆盖。
- C++ `[[abix(...)]]` 契约属性：Clang 前端扫描声明的原始源码前缀，识别 `[[abix(owned|contract|error|error-set|interface|implements, ...)]]` 并在 frontend 产物旁输出 TOML sidecar。compilation 阶段把 sidecar 以源优先方式合入内存中的 `.abic.toml`：按身份（`owned.type`、`contract.function`、`error.function`、`error-set.name`、`interface.name`、`implements` 目标）匹配的条目被源属性替换，不相关的 TOML 条目保留。属性参数（字符串、整数、字符串数组；附在 record/函数上的 `type`/`name`/`function` 默认值）走既有的 owned/contract/error/interface resolver。带标记声明即使没有 `[[import]].symbols` 也会被选中并提取到 ABI，但 `[[abix(...)]]` 只登记契约事实（要导出 C ABI 符号仍需 `[[amc(expose)]]`、`[[cpp.expose]]` 或 `[[expose]]`）。未知种类/参数与非法值以 `file:line:column` 诊断 fail-closed。前向声明/定义按 mangled symbol 去重，重载各自保留属性。由 `free_expose_test.py` 覆盖（84 项，含纯源码契约构建、TOML 覆盖以及非法参数/契约诊断）。
- C++ 源内标记 `[[amc(expose)]]`：Clang 前端扫描声明的原始源码前缀（Clang 不认识该属性并从 AST 丢弃），把带标记的 record/函数视为已选中，无需 `[[import]].symbols` 或 `[[cpp.expose]]`，并自动合成精确的重载选择器；同名函数的源内标记覆盖 TOML `[[cpp.expose]]`。当源内标记选中声明时 `[[import]].symbols` 不再强制；AMC 的 Clang 分析会附加 `-Wno-unknown-attributes`；文档注明合法位置（`export` 之后、`struct`/`class` 之后）。由 `free_expose_test.py` 覆盖（84 项）。
- `[[cpp.expose]]` 重载选择：可选 `params = [...]` 与 `returns = "..."` 按类型拼写（含 `int32_t`/`uint64_t` 别名）解析到 ABI 类型 ID 来选择单个重载；没有选择器或选择器匹配 0 个/多个重载时 fail-closed 并列出候选签名。重载省略 `as` 时追加确定性身份后缀。`.cppm`/`.ixx`/`.cxxm` 输入的生成 thunk 改为 `import <module>;` 而不是包含接口文件（编译时需提供其 BMI）。C++ 投影为 C ABI 导出条目生成消费者侧调用包装（`_amc_extern` 中的原始 `extern "C"` 声明 + `skl.amc.generated.<package>` 下的类型化 inline 包装）；`.cppm` 投影仅保留 primitive 签名。由 `free_expose_test.py` 覆盖（33 项，包含 `.cppm` 模块端到端编译/链接/运行与 C++ 投影包装消费）。
- C ABI 导出表 v1（Metadata Region 扩展 kind 13）：自包含 payload（header + 按 `(signature, function_index)` 排序的 `MetadataExportEntry` + 按 `(signature, entry_index)` 排序的签名哈希索引）。只导出 C ABI 入口（linker symbol 等于规范名，如生成的 `extern "C"` wrapper、`extern "C"`/`export` 函数）；查找先二分哈希索引，再校验完整规范签名/规范名：哈希碰撞但身份不同会被跳过，多个完整匹配返回 `AMBIGUOUS`，去 names 的 region 上带规范名查找 fail-closed。新增 `skl.amc.artifact` 的 `read_c_abi_export_table` / `lookup_c_abi_export` API、`amc metadata --lookup-export <hash> [--name <canonical>] [--format json]`，并在 ABIX `ABI-SPEC.md` §13.1 定义 schema。由 `free_expose_test.py` 与单元测试覆盖。
- `[[cpp.expose]]` 自由函数导出：C++ 命名空间/全局函数由 Clang 前端记录，AMC 在 `[thunks]` 源里生成 `extern "C"` wrapper 并登记为 ABI 函数条目，生产者无需手写 `extern "C"`。`as` 覆盖导出符号（默认 `abix_<净化后的限定名>`）；声明的 `[[adapt]]` 参数与 `abix_result_*` 错误边界与 `[[expose]]` 行为一致。重载会被拒绝而不是猜测。由 `packages/tests/python/interop/free_expose_test.py` 覆盖。
- AMOD-07：版本单一真源。`SKL_AMC_VERSION_*` 与工作区每个 `mcpp.toml` 由 `tools/check_version.py` 一起校验（CI + pre-commit）；provider JSONL schema 改为 `amc.provider/1`，旧 `abix.plugin/1` 仍可读一个版本。
- AMOD-01：`.abic` 支持 `[plugin]`、`[[requires]]`、`[[provides]]`。严格 semver、只接受已知字段、遵守 ABIX 容量上限；`t4` 必须有宿主 `BuildID` 且拒绝 `[[adapt]]`；capability 必须由同一 artifact 的 `[[interface]]` 证明。策略是分发事实，不进入 `TypeID`、`LayoutHash`、`CALL_ABI` 或 `ABIHash`。
- AMOD-02：`amc plugin manifest` 生成定义 `abix_plugin_query` 的 C 翻译单元。`[[requires]]` 是宿主**模块**版本区间；宿主 artifact 证明每个所需接口、校验 `abi_hash`，并提供 capability 的 `interface_id`。T4 把 BuildID 写入 `amc_plugin_extension`（`SKL/AMC/Plugin/Extension.h`）。
- AMOD-03：`.abix` 增加可选 `PLUGIN_POLICY`、`PLUGIN_REQUIREMENTS`、`PLUGIN_CAPABILITIES` section。它们不标记 required，旧 reader 直接跳过；`abi_hash` 与 canonical 编码忽略它们。`amc plugin manifest` 先读 section，读不到再回退 `.abix.meta`。
- AMOD-04：`amc plugin check` 在 CI 中执行 ABIX 的加载期插件图规则：manifest 结构与容量、依赖存在、宿主模块版本、`abi_hash` pin、接口可证、同名异契约 capability、环、重复以及 `t4` BuildID pin；输出 `amc.diagnostics/1`，`code` 为 ABIX `PluginError` 名（`--search-dir`、`--host`、`--build-id`）。
- AMOD-05：`[[implements]].interface_ref = "<artifact>#<Interface>"` 把适配器绑定到宿主接口契约。导入的记录保留宿主的 `interface_id`、版本与方法签名；宿主缺接口、同名异契约、类型未导出或适配器调用形状不同都会使构建失败。`amc verify -c` 也会解析同一组声明。
- AMOD-06：`amc bundle` 生成确定性的 `.abixbundle`，包含分发载荷、`.abix` 镜像与 `.abix.meta`，并分别记录 SHA-256 `artifact_digest`、`image_digest`、`bundle_digest`。`--verify --signature` 校验外部 `abix.signature/1` 信封的摘要绑定；AMC 不实现签名算法，宿主仍需调用 `abix_integrity_provider.verify`。`.abix.meta` 增加 `[build]` 段。
- AMOD-08：插件 C ABI 头 `SKL/AMC/Plugin/CAPI.h` 与 `libplugin_capi` 提供不透明 module handle、`abi_version`/`struct_size` 选项、借用视图和 `amc_plugin_check`。`tools/check_capi_header.py` 用严格 C11 与 C++17 编译消费者；公共头增加 LLVM/Clang include 门禁。C ABI 路径已 LLVM-free：`read_abix_bytes`/`write_abix_bytes` 与标准 C++ 的 core 文件支持层取代 LLVM Support，`amc.plugin` 使用自包含 SHA-256，host LLVM runtime 移到 opt-in 的 `amc.llvm` 包。`ldd libplugin_capi.so` 不含 LLVM/Clang。
- WAMC-10：C / AssemblyScript guest SDK。`--wasm-guest` 可重复（`rust`、`c`、`assemblyscript`、`typescript`、`all`）。C SDK 为 freestanding（仅 `<stdint.h>`/`<stdbool.h>`，固定静态缓冲），可用 Clang `--target=wasm32` 编译；AssemblyScript SDK 生成类型化 record class、canonical codec 与同一个 `on_event` 入口。两者与 Rust SDK 共享 `.wasmcontract` 身份、function id 与 EPCD 错误。
- WAMC-11：TypeScript 声明 + ESM JavaScript helper。`guest/typescript/amc_wasm.d.ts` 描述 record、函数签名与 `AmcResult<T>`；`amc_wasm.js` 提供 canonical codec 与 transport-agnostic 的 `createAmcWasm(transport)` facade。它是宿主侧/AI helper，不是 JavaScript guest runtime。
- WAMC-12：异步事件与 bridge 任务队列。`--wasm-feature async-events` 选择该 feature；guest 保留 `on_event`，新增 `abix_wasm_on_event_ex` / `on_async` / `on_cancel`。生成的 bridge 提供 `submit_event` / `poll_event` / `cancel_task` / `expire_tasks`，带超时隔离与取消。
- WAMC-13：共享内存。`--wasm-feature shared-memory` 选择该 feature；`abix_wasm_shared_span` 是 16 字节 record（offset/len/flags/generation）。bridge 提供 `create_shared` / `validate_shared` / `shared_data` / `release_shared`；`Memory::data` 提供零拷贝视图，运行时无法暴露指针时 shared span fail-closed。

- WAMC-14：嵌套 record、固定数组与 optional 字段。`--wasm-feature nested-records` 选择该 feature。嵌套 POD record 内联编码；`T[N]` 编码为 N 个 packed 元素且无 header；`abix_optional<T>` 编码为 `u32` discriminant、必须为 0 的 reserved，以及 offset 8 处的 value。sidecar 通过合成字段保持现有 `type_id`/`canonical_size`/`fields` schema；record 内的指针、字符串与 span 仍拒绝。

- WAMC-15：wasm64 评估。`--wasm-feature wasm64` 将 `guest_pointer_bits` 设为 `64`，并把 feature 纳入 `wasm_contract_id`；它不是 ABIX target，`target.pointer_bits` 仍为 `64`。canonical offset/length 仍为 `u32`，region 仍受 `UINT32_MAX` 限制。C SDK 可用 `wasm64-unknown-unknown` 编译；Rust target 取决于工具链；生成时输出 `wasm.wasm64.experimental`。

- WAMC-16/17：Python/JS 与 Component Model/WIT 评估报告。`docs/lang/wasm/python-js-paths.md` 对比 Pyodide、MicroPython、RustPython、QuickJS、Javy 与 sidecar 路径；`docs/lang/wasm/component-model-wit.md` 对比 AMC canonical ABI 与 WIT，并建议保留 `wasm_contract_id` 门禁、把 WIT 作为未来的 adapter 投影。

## v0.5.2 — 2026-12-06（2026-12-07 重建）

### 破坏性变更（2026-12-07 重建）

- 基于重建后的 ABIX v0.6.0 tag（`3c5c35c`）重新构建。ABIX 把 WASM feature mask 与 `guest_pointer_bits` 纳入 `wasm_contract_id`，并在 `abix.wasmcontract/1` 中强制要求 `features`。`wasm_profile_version` / `wasm_contract_version` 仍为 `100000`，版本号相同不再代表契约兼容。
- 原始 v0.5.1 / v0.5.2（重建前）生成的产物没有 `features`，使用旧前缀计算 id，源码调用旧 4 参数 `abix_wasm_contract_id`。这些产物属于 legacy，重建后的 v0.5.2 会 fail-closed 拒绝。请用重建后的 v0.5.2（2026-12-07）或更新版本重新生成 contract、guest SDK 与 bridge；不要给旧 sidecar 手工补 `features`。

### 新增（2026-12-07 重建）

- WASM feature 身份贯穿整个投影：sidecar 中排序后的 `features`，bridge manifest 中的 `features` / `features_mask`，`amc context` 中的 `features` / `features_mask`，Rust guest SDK 中的 `WASM_FEATURES*` 常量，`--wasm-feature name`，`wasm_feature_changed` / `wasm_guest_pointer_bits_changed` 诊断，以及基于 ABIX `abix_wasm_check_contract` 的 load gate。

### 新增

- WASM 运行线（WAMC-05/06/08a）。`amc generate -l wasm` 现在写出 `guest/rust/amc_wasm.rs` + `Cargo.toml`、`bridge/amc_wasm_bridge.h/.cpp`、`bridge/amc_wasm_runtime.h/.md` 适配器契约与 `bridge/amc_wasm_manifest.json`。默认 `--wasm-runtime user` 保持 runtime-agnostic；`--wasm-runtime wamr` 才额外生成可选的 `bridge/amc_wasm_wamr.cpp` 参考演示。Rust guest 以 `wasm32-unknown-unknown` 构建，映射 canonical scalar/POD/string/span/handle 与 EPCD 错误，并通过单一通用 import 调用 bridge。runtime-agnostic bridge 核心实现带 generation 校验的 handle table、capability 门禁与带越界检查的 copy-in/copy-out。`--wasm-contract-only` 保留 v0.5.1 的只写契约模式；`--wasm-capability name` 写入 manifest。测试：`amc-wasm-guest-test`（Node 宿主冒烟）与 `amc-wasm-bridge-test`（生成 bridge + C++ 冒烟）。
- WASM 契约门禁（WAMC-07/08b/09）。`amc verify --wasm-contract` 与 `amc diff *.wasmcontract.json` 只比较 WASM-safe 子集，宿主 ABI/package 变化不会误报；`amc diff --format json` 输出 `abix.wasmdiff/1`。`amc context` 增加 `wasm` 段，包含 contract id、safe functions/types 与被拒绝的诊断。新增 `docs/lang/wasm/*`、`docs/ai/wasm-context.md`、`examples/wasm/hello`、native-vs-guest 一致性与 bridge-core 计时。`amc-wasm-contract-test` 覆盖门禁。

## v0.5.1 — 2026-12-06

### 破坏性变更（依赖）

- AMC 固定到 ABIX v0.6.0。C ABI 头迁移到 `SKL/ABIX/CABI/`；runtime ABI 为 `0.3.0`，owner/lease ABI 为 `0.2.0`，lease API 为 `0.1.0`，发现入口为 `abix_module_query`，`abix_str8/16/32` 改为 canonical C 记录。消费者与生成宿主必须针对同一 ABIX 版本重新构建；只导出 `abix_module_query_v1` 的 provider 会被拒绝。

### 新增

- WASM 合约投影，v0.5.1 契约线（WAMC-01..04）。`amc generate -l wasm` 增加 `Language::Wasm`、WASM-safe classifier 与 `abix.wasmcontract/1` sidecar，`wasm_contract_id` 由 ABIX 的 canonical body/hash 计算。命令默认写契约并提示 guest/bridge 在 v0.5.2 生成；`--wasm-contract-only` 静默。`host_abi_id` / `host_image_id` 来自 artifact 与其 `.abix.meta`；`wasm_profile_version` 与 `wasm_contract_version` 为 packed `100000`。
- `[[contract-type]]` 支持 `string-view` / `sequence-view`，用于已经是 canonical ABIX 记录的类型（例如 `abix_str8`），`element` / `mutable` 语义与 `[[instantiate]]` 一致。

### 修复

- 生成的 C++ 改用 `SKL/ABIX/CABI/OwnerLease.h` 与 `SKL/ABIX/CABI/STD/OwnedString.h`；lease 参考夹具链接拆分后的 `abix-runtime-search`，并断言 packed lease API 版本。

## v0.5.0 — 2026-12-05

### 破坏性变更

- AMC 固定到 ABIX v0.5.0（在 ABIX tag 出现前使用提交 `91b6fac8b43a92b91dbdd4f0f976fb2fd14e1868`）。loader 源码 API 变化：`Object::resolve` 改为 `Object::find_symbol`，`load` / `reload` / `unload` 返回 `Status`，`LoadOptions` 选择 `contract` / `raw` / `automatic`，旧 `RawFunction<FnPtr>` 改为 `RawPointer<FnPtr>`。AMC 的 loader 测试对没有 ABIX export table 的模块使用 `LoadMode::automatic`。
- 移除过渡别名 `abix_str_utf8` / `abix_owned_str_utf8`。生成代码、夹具与文档改用 canonical `abix_str8` / `abix_owned_str8`；typed owned view 使用 `abix_owned_text_<enc>`。Rust/C++/Zig 的 owned-string 包装因此变成 `OwnedString8`（typed text 仍为 `OwnedStringUtf8`）。
- AMC minor 版本升到 0.5：`SKL_AMC_ABI_VERSION` 为 `500000`，可选 artifact 共享库使用 `SOVERSION 0.5`。`.abix` wire format 仍为 `400000`，ABIX runtime soname 仍为 `2`。

### 新增

- Zig source frontend Z0–Z3。lexer/parser 能发现 `extern struct`、`opaque`、`enum`、alias、`extern fn` 与 `export fn` 并记录 source location；target-aware layout 计算 primitive/pointer/array/extern struct 的 size/align/offset；builder 生成 ABI 类型、pointee、C ABI 函数与签名 hash。`amc build` 现在通过 `amc-zig` 的 `FRONTEND` capability 接受 `[[import]] language = "zig"`。Z4 增加 packed struct bit 布局、packed union 与 extern union 的 size/align；packed 字段投影为精确字节 blob，tagged union 与 `comptime`/泛型/slice/optional value 仍 fail closed。
- Zig source frontend Z5/Z6。同一 Zig 源码构建 native library 与 `.abix`，C++/Rust/Zig consumer 调用同一批函数、读取同一套 record 布局，并覆盖 `[[owned]]` widget 与 `[[error]]` result。非 ABI 项目声明（普通 `fn`/`struct`、`test`、`comptime`、全局变量、`@import`）会被跳过且不进入导出面；被选中或被引用时仍会带原因失败。`[[zig.expose]]` 为 `comptime @export` 或导入模块符号声明具体 C 签名。`amc-zig-project-test` 覆盖多文件项目与跳过/expose 策略；安装 `zig` 时，`amc-zig-oracle-test` 用 `zigc @sizeOf`/`@alignOf`/`@offsetOf`/`@bitOffsetOf` 对照布局。版本化子集契约见 `docs/lang/zig/subset*.md`。

## v0.4.3 — 2026-12-05

### 新增

- Zig 的 ABIX owner 与 owned-view RAII。`amc generate -l zig` 为 `abix_owner_<T>` 生成 `OwnerOf<T>`，为 `abix_owned_str*` / `abix_owned_text_<enc>` / `abix_owned_span_<T>` 生成 `OwnedString*` / `OwnedText*` / `OwnedSpan*`。`from_raw` 校验 owner envelope（`flags == 0`、owned/copied、object 与 destroy 非空）；`deinit` 通过 `owner.destroy(owner.object)` 恰好释放一次并清空 owner，重复调用为 no-op；`into_raw` 转移所有权。owned string 暴露 `view`/`slice`，owned span 暴露 `items`/`len`/`is_empty`，两者都暴露 `module_instance`。
- Zig comptime 断言覆盖 enum tag、alias、array、bitfield、union 与 packed record。enum 断言 size、align 与 `@typeInfo(E).int.bits`；alias 与 array 断言 size/align；bitfield、union、packed 保持精确字节 blob，只断言 size/align，不声称字段 offset。投影还记录 `pointer_bits` / `endianness`，消费者 target 数据模型不一致时直接编译失败。
- `amc generate -l zig` 在投影目录写出 `build.zig` 与 `build.zig.zon`。脚本暴露 `amc_abi` module 与 `zig build check`（编译投影与签名检查），不链接 provider，也不接管消费者构建。不是 AMC 生成的 `build.zig` 会被保留，生成内容改写 `amc_build.zig`。
- `amc-zig-layout-test` 用包含 enum、alias、array 字段、bitfield record、union 与 packed record 的 fixture 覆盖上述投影，并在干净目录运行 `zig build check`。
- container 与 Box provider 测试新增 Zig consumer，与 C++/Rust consumer 共享同一个 artifact 与原生库，覆盖 owned string/span view、owner handle、所有权转移、重复 `deinit` 以及 borrowed / missing destroy 拒绝。

### 修复

- Zig 动态 string view 的校验不再拒绝运行时 encoding。`abix_str8` / `abix_str_utf8` 的 encoding 由 view 携带，只有 typed `abix_text_<enc>` 才钉死 tag。
- `amc_signature_check.zig` 为记录类型参数加上 `abi.` module 限定，并断言 `callconv(.c)`；此前记录类型参数会引用未声明标识符。
- Zig 为数组与命名空间类型名生成的常量使用合法标识符前缀，不再产生 `unsigned char[8]_ABIX_*` 这类声明。

## v0.4.2 — 2026-12-05

### 新增

- `amc-zig-helper`：`amc-rustc-helper` 的 Zig 对应物。它生成临时 `@typeInfo` probe，导入目标 Zig 模块，并写出 `amc.zig.semantic/1` 文档，包含类型 kind/size/align/fields 与函数签名。支持 `--types`、`--functions`、`--opaque-types`、`--library`/`--library-path`，目前 host-only。源码 parser 仍是默认路径；helper 是可选的编译器事实提供者。`amc-zig-helper-test` 覆盖 extern struct 布局、enum tag、opaque、函数签名、未知符号与非法标识符。
- C++ 重载成为一等 ABI 条目。前端为每个函数记录 Clang mangled linker symbol，`function_identity` 把 call shape（`variadic` / `this` / calling convention）纳入身份，call-ABI record 也按该身份索引。Rust 与 Zig 在源码名重复时使用稳定的 `name_<identity>` 形式，并绑定记录的 symbol（`#[link_name]` / Zig extern），因此 `f(int)`、`f(int, ...)` 与 `f(double)` 可以共存并正确链接。
- Rust provider 把 `#[export_name = "..."]` 与 `#[link_name = "..."]` 记录为 `Function.symbol`；Rust `extern "C"` 函数即使以不同名称导出，生成的 `#[link_name]` 也会指向真实符号，而不是源码名。
- `[[owned]]`、`[[contract]]`、`[[error]]` 的 name-based 引用现在与 `[[interface]]` / `[[implements]]` 一样，对重载名报歧义错误。
- `amc verify` / `diff` 按 identity 匹配重载，并在 added/removed detail 中带上 linker symbol 与 identity；link symbol 变化报告 `FUNCTION_SYMBOL_CHANGED`。
- `-DAMC_ARTIFACT_SHARED=ON` 将 artifact 层（`abix-format`、`abix-abi`、`abix-metadata`、`abix-tools`、`amc-platform`、`amc-io`）构建为带版本的共享库：`SOVERSION 0.4`、隐藏可见性、`$ORIGIN` RPATH。默认仍是静态归档，provider 模块、生成产物与 interop 夹具继续按路径链接归档。
- `SKL_AMC_API`（`include/SKL/AMC/Export.h`）标注导出的 C++ 面，在 Windows 上映射为 `__declspec(dllexport/dllimport)`；`skl_amc_abi_version()` 报告 `SKL_AMC_ABI_VERSION`，消费者可在启动时发现头文件与库不匹配。
- `docs/architecture/cpp-abi-policy.md` 定义 artifact 层 ABI 规则，并由两道门禁执行：`amc-version-test` 与 `amc-abi-export-test`（`tests/abi/exported_symbols.txt` 快照，静态构建输出 SKIP）。
- `include/SKL/AMC/Version.h` 是唯一版本系统，建立在 ABIX 的 `SKL/ABIX/Util/Version.h` 之上：`SKL_AMC_VERSION_NUMBER(major, minor, patch)` 打包为 `major * 10'000'000 + minor * 100'000 + patch`，`SKL_AMC_VERSION` / `SKL_AMC_VERSION_STRING` 由三元组派生，运行时由 `skl_amc_version_string()` / `skl_amc_version_number()` 报告。`CMakeLists.txt` 从该头文件读取三元组，因此 `project(AMC VERSION)`、安装包版本、provider 上报版本与 `amc --version` 不会漂移。
- Rust 投影安全 facade：生成代码新增 `pub mod safe`，校验 owner handle，并用 `OwnerOf*` / `OwnedString*` / `OwnedSpan*` 包装代替裸 handle；产生 owner 的调用返回 `Result<_, OwnerError>`。消费者 crate 可以启用 `#![deny(unsafe_code)]`；生成模块自身局部允许 `unsafe_code`，避免消费者 lint 命中实现。
- `OwnerOf*` / `OwnedString*` / `OwnedSpan*` 新增安全的 `from_handle` / `into_handle`；`from_raw` / `into_raw` 仍保留为 `pub unsafe` 逃生口。
- `OwnedString*` 新增 `as_bytes` / `as_str`；`OwnedSpan*` 新增 `as_slice` / `len` / `is_empty`，消费者不再需要 `core::slice::from_raw_parts` 或裸指针解引用。
- 安全 facade 覆盖 ABIX-STD 借用视图：`&str` 参数重建为 `abix_str_utf8`（UTF-8、reserved 为 0），`&[T]` 参数重建为 `abix_span_<T>`，长度来自 Rust 借用。字符串/切片入口不再需要 `unsafe`；返回借用视图或其它裸指针契约仍保持 unsafe。
- 源码中的 `&T` / `&mut T` record 参数以 Rust 借用进入安全 facade，裸指针仍保持 unsafe 契约。`OwnerOf*` 新增 `as_ref` / `as_mut`，可在不暴露裸 object 指针的情况下借用 owner 载荷。
- 生成 `LeaseHost`：校验 ABI 版本、struct size 与 `acquire`/`release` 入口，然后通过 `guard(module, create)` 获取 lease，不再直接接收裸指针。`LeaseError` 区分 `InvalidApi`、`InvalidRegistry`、`AcquireFailed` 和 `CreateFailed`。裸指针版 `LeaseGuard::acquire` / `adopt` 继续保留。
- Rust helper 失败时会保留 helper stderr 的前几行，rustc 诊断（`error[E…]`、位置和消息）会出现在 AMC 的 warning 或致命错误中，而不是只报告退出码。
- 生成 `Owned*::create` 改用内部 `from_ptr` helper，生成模块允许 `unused_unsafe`，投影不再产生嵌套 unsafe 警告。
- `examples/rust/ffi-workspace/`：一个真实 Cargo workspace（provider cdylib + consumer bin），端到端运行 `amc build`、Cargo、`amc generate` 和 `#![deny(unsafe_code)]` consumer。`amc-rust-workspace-example-test` 会在临时副本中运行同一流程。
- `tests/interop/opencv/`：可选的 OpenCV 桥接测试。Rust provider 调用 C++ `cv::Mat` shim，AMC 管理 `Box<OpencvMat>` owner handle，`#![deny(unsafe_code)]` consumer 通过安全 facade 读写数值并调用 `cv::sum`。OpenCV 或 pkg-config 不可用时 CTest 会跳过。
- `amc coverage <artifact.abix> --binary <path>` 是导出面覆盖门禁：把二进制的导出符号与 artifact 声明的面比较，报告“二进制里有、artifact 里没有”的项——`.dynsym` 中的函数，以及作为类型证据的 vtable/typeinfo 符号。`amc diff` 只比较两个 artifact，因此 `[[import]].files` 漏掉的头文件、`[[import]].symbols` 漏掉的类型此前完全不可见。`--dwarf` 还会读取 `.debug_info` 中带 linkage name 的函数（可发现 hidden visibility 导出），`--format json` 输出 `abix.surface/1`，出现漂移时返回 1。已声明的类型覆盖其成员；变量不在 `.abix` 模型中，因此不参与比较。
- `amc coverage <artifact.abix> --binary <path> --dwarf --layouts` 把源码声明的 record/alias/enum 布局与 DWARF 定义比较：字节 size、字段 offset、字段宽度、bit-field 宽度与绝对 bit offset，以及存在时的 `DW_AT_alignment`。不一致返回 `1`；没有调试类型信息的二进制报告为 `missing-debug`，结果保持 `covered (layouts unverified)`，除非使用 `--strict`。`--layouts` 隐含 `--dwarf`，`module.sources` 会把合成的支撑类型排除在比较之外。JSON 报告新增 `layouts` 对象（`abix.surface/1`），包含每类型的 `header`/`dwarf` 记录与 issues。`amc-layout-coverage-test` 覆盖匹配 provider、header/二进制漂移（size、offset、width、bit-field）与 stripped 二进制。
- `amc coverage --pdb [--pdb-path <file>]` 为 `amc coverage` 增加 Windows PDB（CodeView）调试信息来源，使用 LLVM 原生 PDB reader：`S_PUB32` public symbol 构成函数面，TPI 类型流提供 record/union/enum 布局（字节 size、字段 offset、字段宽度、bit-field 宽度与 offset）。`--layouts` 现在同时隐含 `--dwarf` 与 `--pdb`；每个 reader 只处理自己认识的格式，因此同一条 `--layouts` 命令在 ELF 与 PE/COFF 上都可用。观测到的 size 按来源标注（`dwarf=` / `pdb=`），没有 PDB 的镜像报告 `missing-debug`（不是 compatible），显式 `--pdb-path` 缺失属于 I/O 错误；`amc-pdb-coverage-test` 交叉编译 DLL + PDB，覆盖匹配布局、漂移与无 PDB 场景。静态 LLVM 回退现在链接 `debuginfopdb`。
- C++ 前端默认 fail-closed。union record、packed record（`__attribute__((packed))`、`#pragma pack`）、匿名 struct/union 成员、字段名冲突和 flexible array member 都会带 `file:line:column` 与原因报告，`amc build` 返回非零，而不是写出静默遗漏它们的 artifact。`.abic.toml` 的 `[[ignore]] declaration = "<record>"` 是显式逃生口；匹配不到任何诊断的签字会产生警告。`[[ignore]]` 列表进入实例化缓存键，删除签字后不会复用当初接受该构造的 artifact。STL、模板与引用拼写仍按 opaque blob 处理，不进入该门禁。
- C++ 与 Lua/Aue 投影现在位于 `skl::amc::generated::<package>`，使用 inline namespace：单个 artifact 保留历史的 `skl::amc::generated::Foo` 拼写，两个都定义 `Foo` 的 artifact 可以在同一个翻译单元中包含。`amc_abi_check.hpp` 使用 package 限定拼写。Rust/Zig 依赖各自的 module/import namespace。见 [C++ 投影](docs/lang/cpp/advanced_zh.md)。
- `amc generate -l rust --rust-no-metadata` 同时省略内嵌 ABIX Metadata Region 与 reader，只保留类型声明、raw extern 与包装函数。zlib killer demo 默认让 Rust consumer 使用共享 `skl-abix-metadata` crate，并同时保留 embedded / shared / no-metadata 三种投影（4 函数夹具分别为 1,243 / 319 / 114 行）。见 [Rust 投影](docs/lang/rust/advanced_zh.md)。
- `amc-killer-demo-test` 是 zlib 端到端演示：一个 C++ provider + C++/Rust/Zig/Lua 四个消费者，字段宽度漂移由生成的 `static_assert` 拒绝，函数签名漂移由 `amc diff` 报告，不匹配的 `.so` 在 `dlopen` 前按内嵌 metadata 身份拒绝。Rust consumer 使用生成的 `safe` facade 和 `&[u8]` span 参数，没有 `unsafe` 块；裸指针包装仍保留给高级调用者。Lua consumer 加载生成的 LuaJIT 绑定模块，不再手写 `ffi.cdef`；陈旧布局条目会在模块加载时失败。工作目录保留在 `<build>/tmp/killer-demo`（或 `KILLER_DEMO_DIR`），可查看生成包装与 artifact。见 [killer demo](docs/amc/killer-demo_zh.md)。
- `amc-brownfield-demo-test` 是 killer demo 的无源码对照面。阶段 1 从系统 `/usr/include/zlib.h` 构建契约；阶段 2 删除生产侧配置，用 C++/Rust/Zig/Lua 对系统 `libz.so` 消费该 artifact。测试断言消费者 workspace 中不存在 `api.hpp`、`api.cpp` 或 header 副本，并用 `amc coverage` 报告声明面与导出面的差集（常见 Linux zlib 上 5 个声明 vs 88 个导出）。见 [棕地 demo](docs/amc/brownfield-demo_zh.md)。
- `amc generate -l lua --lua-ffi` 写出 `amc_lua_ffi.lua`：面向消费者不拥有的 C ABI 的 LuaJIT FFI 绑定模块，是 Rust/Zig 投影在 Lua 侧的对应物。它包含 `ffi.cdef` 文本、把 `ffi.sizeof`/`ffi.offsetof` 与 artifact 布局对比的加载期校验、为每个 `abix_span_*` 记录生成的借用 helper，以及会拒绝缺少已声明符号的库的 `load(path)`；FFI 无法精确描述的聚合保留为字节块。Aue `lua_State` 契约（`-l lua -o *.hpp`）不变。见 [Lua 投影](docs/amc/amc_zh.md)。
- `amc-hostile-corpus-test` 用真实公开头文件跑 `amc build`，公开 zlib、SQLite、Vulkan、libpng、OpenSSL 与 `linux/if.h` 的 support/reject/ignore 矩阵。矩阵与新增语料规则见 [hostile corpus](docs/architecture/hostile-corpus_zh.md)。
- `-DAMC_ABIX_RUNTIME_PROFILE=c` 在 AMC 拉取 ABIX 时转发 `ABIX_RUNTIME_PROFILE=c`，并为 AMC 定义 `SKL_ABIX_PROFILE_C=1`。`amc-freestanding-generated-test` 用 `-ffreestanding -fno-exceptions -fno-rtti -nostdlib++` 编译 AMC 生成的 C++ 投影和 lease/module smoke，并链接 C-profile runtime；`tools/run_c_profile.py` 负责构建、运行并输出可执行文件 size。
- `amc-generation-determinism-test` 是生成物确定性门禁。两个不同绝对路径的干净构建必须产出字节相同的 `.abix`、metadata、semantic 与 lowering 文件，C++/Rust/Zig/Lua 四种投影也必须字节相同。Source Origin 现在相对配置目录保存（目录外头文件只保留 basename），checkout 路径不再泄漏进 artifact。
- `amc verify` 在没有 call-ABI classifier 的目标（AArch64、RISC-V）上报告 `call_abi_unsupported` 并返回非零；`--allow-unsupported-call-abi` 是显式的纯 layout 校验逃生口。README 与平台支持文档已按架构列出该矩阵。
- `amc-lease-interleaving-test` 是 lease/module 并发门禁：逐格覆盖状态 × 事件表，并对真实 `ModuleControl` / `ModuleTable` / `LeaseRegistry` 代码重放 3 线程 × 5 事件模块程序的全部 756,756 种交错和 3 线程 × 4 事件 registry 程序的全部 34,650 种交错。`-DAMC_TSAN=ON` 会用 ThreadSanitizer 构建该门禁和真实线程 Host 压力测试；`tools/run_tsan_lease.py` 配置独立 TSan 构建并运行两者，CI Linux job 会调用它。状态表与内存序表见 [lease runtime](docs/architecture/lease-runtime_zh.md)。

### 修复

- Rust helper 现在同时接受 Linux 的两种 vendor 拼写：LLVM 的 `x86_64-pc-linux-gnu` 与 rustc 的 `x86_64-unknown-linux-gnu` 会解析到同一 target。`default_rust_triple` 的回退也会把 `-pc-linux-` 归一化为 `-unknown-linux-`，因此 rustc 不可用时 AMC 不会转发 rustc 拒绝的 triple；布局 probe 使用实际被接受的拼写，而不是请求时的拼写。
- 显式 `ms_abi` / `sysv_abi` 属性即使等于宿主默认 ABI 也会被正确记录。Clang 会把属性保留在 `AttributedType` 上，却在 Windows 上把 `ms_abi` 归一化为 `CC_C`；只读 `getCallConv()` 会让 Win64/MSVC 函数产出 Itanium/SysV artifact。
- `[[import]].symbols` 与 `[[export]].symbols` 改为 fail-closed：清单中匹配不到任何声明的条目会让构建以 `symbol '<name>' was not found in the imported files` 失败。此前该清单被当成过滤器，拼错、改名或条件编译导致声明不存在时会静默产出更小的 artifact，而 `amc build` 仍然是绿的。C++ 与 Rust 前端校验导入清单，build/verify 在加载 artifact 后再次校验，并且符号清单已纳入实例化缓存键，避免换清单后复用旧选择。
- 当二进制没有任何导出函数时，`amc coverage` 改为 fail-closed：`declared_functions > 0 && binary_functions == 0` 现在报告 `no-evidence` 并返回 `2`，而不是 `covered`，除非传入 `--allow-empty`。文本结果与退出码使用同一套 `strict`/layout/evidence 策略（`--strict` 下缺失声明显示 `drift` 而不是 `covered`），`--dwarf` 在没有 linkage name 时回退到 `DW_AT_name`，因此 `-fvisibility=hidden -g` 的 C 库也可检查；没有 vtable/typeinfo 证据时类型行显示 `covered=n/a`。
- 生成的 C++ ABI 校验不再为 typedef 别名发出 `offsetof(<alias>, underlying)`。投影会用合成 `underlying` 字段建模别名，但别名就是目标类型本身，没有该成员；别名只保留 size/align 检查，底层 record 继续保留字段检查。
- 生成的 module-query thunk 把 manifest 变量改名为 `amc_module_manifest`，避免与较新 ABIX 的 ModuleABI 头中全局 `abix_module_manifest` typedef 冲突。
- C++ record 的 field range 不再吸收解析嵌套类型时追加的字段；父类型的 `field_count` 只覆盖自身直接字段与基类。匿名 union/struct 使用稳定的 per-parent 名称，而不是绝对源码位置；被接受的 union/packed record 会投影为精确 size 的 opaque blob，而不是带重叠 offset 的平铺 struct。
- ABIX `8d0f2e1`：lease 状态机对 `leases` / `pin_status` 使用 release store，与无锁 idle 读者的 acquire load 配对。此前的 relaxed store 在互斥锁下安全，但在弱内存序目标上无法保证跨变量 idle 快照的顺序。

### 破坏性变更

- target 配置收敛为 `cpp` 与 `rust` import 共用的单一 `[[import]].triple`；省略时 C++ 使用工具链默认 target，Rust 使用 rustc host triple，`triple = "host"` 显式表示该默认值。`[target]` 降级为可选的 `pointer_bits` / `c_long_bits` 断言；`arch`、`os`、`abi`、`endianness` 已移除并会带迁移提示被拒绝。具体 target facts 由 triple 推导并记录到 artifact；triple 不能与 `flags` 中的 `-target`/`--target` 同时使用。helper 实际运行但拒绝源码现在是致命错误；只有 helper 不可执行时才回退到 parser。
- `symbols` 中匹配不到任何声明的条目现在是硬错误。此前静默放过拼错、改名或条件编译符号的配置会失败，直到清单被修正；删除该条目或修正拼写。
- `amc build` 在声明面包含前端无法建模的构造（union、packed record、匿名 struct/union 成员、字段名冲突、flexible array member）时现在会失败；此前这些声明被跳过且构建成功。用 `[[ignore]] declaration = "<record>"` 显式接受；曾被静默遗漏的 artifact 需要重新生成。
- 与 ABIX v0.4 同步：要求进程级运行时 C ABI、CLE v2 结构化布局身份、call-ABI digest 以及 checked/raw 两种接口绑定。`find_package(ABIX 0.4.2)` 成为最低版本；默认 `AMC_ABIX_REF` 为已发布的 `v0.4.2` tag。ABIX v0.5.0 含破坏性 loader/ABI 变更，本线不消费。
- `.abix` 容器版本改用打包数值方案并从 `0.4.0` 重新开始（`SKL_ABIX_FORMAT_VERSION == 400000`）。Header 的 version 字段由 `u16` 扩为 `u32`，Header 从 20 字节变为 24 字节；先前 `1`–`5` 计数器写出的 artifact 会被直接拒绝，而不是按旧布局解码。`amc-dump` 输出打包后的数值。
- `amc_abi_check.hpp` 不再为非 standard-layout 记录或含 private/protected 非静态成员的记录生成 `offsetof`/字段宽度断言；这类记录只保留 size/alignment 检查，因为成员名在该上下文中不可用，且 `offsetof` 只是 conditionally-supported。
- Rust 默认投影恢复 standalone：内嵌 metadata parser。`--rust-shared-metadata` 才依赖本地 `skl-abix-metadata` crate（仍未发布）；`--rust-embedded-metadata` 显式指定默认行为。
- 生成代码的 `OwnerOf*::destroy` 改为 `unsafe`：调用者需声明 provider 模块 lease 仍然有效；`LeaseGuard<OwnerOf*>` 仍是安全销毁路径。`OwnedString*::as_str` 现在会先拒绝非 UTF-8 的 `encoding` 标记和非零 `reserved` 字段，再校验 payload。
- 生成的错误类型（`LeaseError`、`BindError`、`OwnerError`、`OwnedStringViewError`、命名错误集与函数级 status 包装）实现 `core::fmt::Display` 与 `core::error::Error`；单元枚举标记 `#[non_exhaustive]`。
- Zig 在所有入口明确标注为实验性 backend-only 投影（`amc --describe-language zig` 输出 `maturity=experimental`，生成文件头与 Zig 文档均带状态说明）。`[[owned]]` handle 现在生成 `OwnerOf<Type>` RAII，extern 显式声明 `callconv(.c)`，可选 `amc_signature_check.zig` 对函数签名做 comptime 断言。仍无 Zig 前端与完整 `build.zig` 集成（当前生成集成片段）。

## v0.4.0 — 2026-11-10（已被当前 0.4.0 线覆盖）

### 新增

- Rust Semantic IR 扩展：`.semantic` 新增 `rust` 对象，保存 generics、traits/impls、`Result` errors、lifetimes、trait objects 和 async functions；impl 条目还会记录具体的 associated type 值（如 `type Unit = f64`）。 ABIX 可投影的 types/functions 仍在 ABI 视图中。
- Rust 显式泛型选择：`--instantiate Template=arg1,arg2` / `[[instantiate]]` 按请求输出具体本地实例，不再枚举所有 monomorphization。
- `.abic.toml` 的 `[rust] features` 会转发给 helper；没有 Cargo manifest 时仍记录 CLI features。
- Rust `[[error]]` 契约会自动复用匹配的 helper error enum 作为 error set（名称和非零 variant code），domain、success 和 value slot 仍由显式契约决定。
- `tools/rustc-helper/`：`amc-rustc-helper` 现在是真正的 `rustc_driver` 语义生产者。它输出 `amc.rust.semantic/1` envelope，并提取嵌套 module 中的 `repr(C)` / `repr(transparent)` / packed / align / union / enum 记录、具体泛型实例、public `extern "C"` 函数（含 `impl` 关联函数）、泛型声明、trait/impl 元数据和 `Result` error enum。构建需要 `rustc-dev`。
- `[rust] helper` 配置：`amc-rust` 将 helper 的 types/functions 导入 ABIX/Semantic IR，与源码 parser 交叉校验布局，并写出 semantic sidecar。helper 已证明的语法如果 parser 无法建模，parser 错误会降级为 warning；helper 不可用时仍回退到 parser/probe。
- Cargo metadata 集成：helper 通过 `--manifest-path`（或从 `--source` 向上发现的 manifest）读取 `cargo metadata`，填充 crate name、edition 和声明的 features，并支持 additive `--features`。
- Rust edition 选择：`[rust] edition`（2015/2018/2021/2024）会转发给 helper；未设置时由 Cargo manifest 提供 package edition，否则使用 2021。helper 报告 rustc 实际编译使用的 edition，并在 `cargo.edition` 保留 Cargo package edition。
- Cargo workspace 事实：helper 记录 package id、manifest 路径、workspace root、target directory、workspace/default members 和依赖（kind、requirement、optional、path）。`[rust] manifest` 与 `[rust] target` 会转发给 helper，事实保存在 `.semantic` 的 `rust.cargo`。
- 显式泛型实例现在支持 primitive、非泛型本地类型和 const generic 十进制整数。未知名称、多余参数和非法 const 值会 fail closed，不再生成猜测的实例。
- Rust 容器契约：`[[adapt]]` 将 `[[rust.expose]]` 暴露的 `String`/`&str`、`Vec<T>`/`&[T]`、`Option<T>` 参数映射到 ABIX-STD StringView、SequenceView、Optional 边界类型。AMC 合成边界 record，生成 `#[repr(C)]` 结构和 marshal 代码，并记录 lowering。ABIX v0.4.0 owner handle 与 owned view 已接入。Rust 投影生成 `OwnerOf*`、`OwnedString*`、`OwnedSpan*` RAII 包装，Drop 通过 owner handle 释放；C++ 投影生成 move-only 的 `OwnerOf*`、`OwnedString*`、`OwnedSpan*`（任意 owned span 元素在投影边界擦除为 `void`，通过 `data<T>()` 取回；Zig backend 暂缓到后续）；owned String/Vec 使用带 header 的分配，使 `owner.object == view.data`：`Box<T>` 可映射到 `abix_owner_<T>`，owned `String`/`Vec` 返回值映射到 `abix_owned_str_utf8` / `abix_owned_span_<T>`（view + owner，通过 `owner.destroy` 释放）。`Option<T>` 返回值映射到 Optional 边界。`[[contract]] params = ["owned-view"]` 让 `String`/`Vec` 参数消费 ABIX owned view：适配器复制 payload，并通过 owner handle 释放调用方的分配。owner handle 参数在运行期拒绝 `borrowed` 模式，不再接管调用方仍持有的对象。 64 位 owner handle 的规范布局在配置期从 ABIX 的 `ABIX_OWNER_HANDLE_JSON` 读取，不再由 AMC 镜像。生成的 RAII 包装在接管 handle 前会拒绝空对象、borrowed 模式和缺失的 destroy。owner handle 现在携带 Host 设置的 provider module instance（`amc_module_set_instance`），不再硬编码为 `0`，为接入 ABIX lease C ABI 做准备。生成的 Rust/C++ RAII 包装提供 `module_instance()`，用于诊断和 lease 关联。`Box<dyn Trait>` 会作为 fat pointer 明确拒绝，不再降级为 thin owned handle。`Vec<T>` / `Option<T>` 适配现在除 primitive 外还支持本地 `#[repr(C)]` record 元素；owned `Vec` marshal 要求 `Clone`。嵌套字段解析不再把父 record 的字段区间与元素类型新增的字段混在一起。
- 公共 lease 运行时与生成的 guard：`SKL/AMC/Support/LeaseRegistry.h` 实现 ABIX lease C ABI 的 Host（registry、module table、acquire/release、draining/CLOSING）。C++ 与 Rust 投影生成 move-only 的 `LeaseGuard<OwnerOf*>`，在 create 前 acquire、在 release 前 destroy、create 失败时释放 lease，并拒绝不兼容的 API。生成的 owner handle 携带 Host 设置的 module instance。见[lease 运行时](docs/architecture/lease-runtime_zh.md)。
- Lease API 元数据：ABIX v0.4.0 包含 `ABIX_LEASE_API_JSON`（`share/ABIX/lease_api.json`），`amc-rust` 会读取其中的 `struct_size`、对齐、字段 offset 和状态值，用于生成 Rust lease 声明。v1 布局仍作为旧 ABIX 包的回退。`AMC_ABIX_REF` 现在为 `v0.4.2`。
- `Box<T>` 走显式 owned-handle 路径：`[[adapt]] native = "Box" target = "*mut T"` 加上 `[[owned]]` create/destroy 和 `[[contract]]` 所有权模式。机械配对可用 `create = "auto"` / `destroy = "auto"` 自动生成（`Box::new` / `Box::from_raw`），`release = "auto"` 复用匹配的 owned destroy。容器返回值在 owned 契约落地前仍明确拒绝。
- 标准容器事实：`Option<T>`、`Box<T>`、`String`、`Vec<T>` 的出现位置记录在 `.semantic` 的 `rust.containers`。选中进入 ABI 时会要求显式 `[[contract]]`，不会假设 niche 布局或所有权。
- `AMC_BUILD_RUST_HELPER=ON` 会用 Cargo 把 `tools/rustc-helper` 构建到 build 目录（仅在 helper 进程内设置 `RUSTC_BOOTSTRAP=1`），并安装到 AMC 工具旁边；未开启时测试仍按需构建 helper。
- `amc-rust-helper-test`：用 Cargo 构建 helper，验证 generics/traits/errors/cargo metadata，用 rustc `size_of`/`align_of`/`offset_of!` probe 交叉校验布局，并检查 AMC 导入路径。
- `tools/rustc-helper` 改为 Cargo 项目（`Cargo.toml`、`Cargo.lock`、`build.rs`）。命令行交给 `clap`，envelope 交给 `serde_json`，workspace 事实交给 `cargo_metadata`，不再手写参数与 JSON 解析。
- Rust 投影：原始 FFI 声明移入 `raw` 模块；生成的包装保留源码函数名，纯值类型为安全 `pub fn`，指针/owner 契约为 `pub unsafe fn`，所有原始调用统一走生成的 `amc_ffi!` 宏。`Owned*` 和 typed `Result` 包装使用同一宏。
- `tools/imhex/`：为 ABIX v4 `.abix` artifact 和 ABIX Metadata Region 提供 ImHex Pattern Language 定义，覆盖 section directory、全部 record table、extension 契约、字符串名称和嵌入到 native binary 的 `.abix.metadata`。
- `tools/run.py` 默认把 AMC 测试产生的二进制保留到 `build/tmp`（可用 `--artifact-dir` 覆盖），并导出 `AMC_ARTIFACT_DIR`、设置 `TMPDIR`/`TMP`/`TEMP`，使 `.abix`、native library 和测试可执行文件在测试结束后仍可用于检查。

### 破坏性变更

- 采用 ABIX v0.4.0 的显式 ABIX-STD 布局：`abix_optional`、`abix_result`、`abix_str`。`AMC_ABIX_REF` 改为 v0.4.0，并要求 `find_package(ABIX 0.4.0)`。
- 旧 v0.3.x `.abix` artifact 与生成代码不兼容；必须用本树重新生成。

### 平台

- AMC 与 ABIX 只支持 64 位平台。32 位和 16 位目标不受支持，无限期延后，不在 v0.4.x/v0.5.0 路线图中。支持 32 位需要重新设计 64 位/128 位身份 hash 以及对指针敏感的 ABIX metadata/query 表；owner/lease ABI（`module_instance`、`abix_lease`）也是 64 位。Rust 前端现在会拒绝 `pointer_bits != 64`，不再输出尽力而为的布局。见[平台支持](docs/architecture/platform-support_zh.md)。

### 范围

- 可选的 `amc-rustc-helper` 在 v0.4.0 中覆盖 Linux：源码、构建和 `-DAMC_BUILD_RUST_HELPER=ON` 安装已验证。Windows/macOS 的 helper 验证与预编译分发延后到 v0.4.x；Rust 前端保留 parser/probe fallback。
- `repr(C, packed)` / union 的 backend emission 仍延后到 v0.4.x/v0.5.0。v0.4.0 只保留布局验证，不生成 packed/union 绑定。
- v0.4.0 提供 Cargo workspace fixture 及其 workspace/member/path dependency/target 事实；完整的真实项目 fixture、Cargo profile 与 extern dependency 事实延后到 v0.4.x。
- Zig 高级语义仍属于 v0.4.x/v0.5.0，不是 v0.4.0 验收项。

### 变更

- 文件 I/O：CLI、`.abix` / `.semantic` / `.lowering` artifact、构建缓存拷贝、metadata sidecar 和 symbol store 现在通过新的内部 `amc-io` target 使用 `llvm::MemoryBuffer`、`llvm::raw_fd_ostream` 和 `llvm::sys::fs`。路径保持 UTF-8 `StringRef`/`std::string`，Windows 不再依赖 `std::filesystem::path` 到 `std::string` 的隐式转换。cache entry 使用 `llvm::MemoryBuffer::getFile`/`getFileSlice`；目录遍历、状态、create/remove/rename 和 cache 统计使用 `llvm::sys::fs`。fmt 现在只负责格式化和控制台输出，不再做文件 I/O。`std::filesystem` 仍用于 path 运算。

- `amc` CLI 和 `amc-cpp` / `amc-rust` / `amc-zig` provider 改用 LLVM `CommandLine` 解析参数。每个命令都是注册的 subcommand，使用类型化选项并自动提供 `--help` / `--version`；手写 argv 循环、手工拆分 `--format=` 和手写 usage 文本已移除。命令拼写通过 MICS `SKL_RFS_ENUM` 统一注册，不带命令运行时会输出 LLVM 的 subcommand 总览。`--error-format` 和每个命令的 `--format` 都是真正的 LLVM 选项，通过 callback 选择错误信封。CLI 采用 git 风格的 `amc <command> [options]` 形式：选项写在命令之后，因此不再需要 argv 重排或引导扫描。每个命令在实现旁边注册 handler，分派改为表查找而不是 switch。
- 语言、provider capability 和 cache action 的分派改用 MICS 注册枚举：`Support/Language.h` 中的 `Language` / `Capability`，以及 `Compilation/Reflect.h` 中的 `CacheAction`。`generate` 的语言链、provider capability 匹配和 `cache stats|prune` 分支改为枚举/表驱动，不再使用字符串比较。
- 函数签名和 record 字段中的 trait object（`&dyn Trait` / `*const dyn Trait`）会被明确拒绝；它是 fat pointer，没有显式契约时 AMC 不再把它降级为 thin pointer。
- Rust semantic 重新加载时也会恢复 async functions 以及其他语言扩展。
- C++ namespace 统一为 `skl::amc`（生成代码为 `skl::amc::generated`），C++ 枚举值使用 `UPPER_SNAKE_CASE`。
- Core/Semantic/IR/Diagnostics/Compilation/Artifact 的枚举名称与解析改由共享 MICS `SKL_RFS_ENUM` 表驱动，不再维护本地 switch。
- `evaluate_optional` / `evaluate_result` / `evaluate_string_view` 支持 v0.4.0 的显式 `reserved` 布局，并拒绝非法的 reserved 字段。
- 合成的 StringView 边界与 C++ thunk 包含显式 reserved 字段；error-boundary 的值字段索引跟随新的 `status, reserved, value` 布局。
- Rust/Zig/C++ interop fixture 改用显式布局。

### 验证

- Linux CTest：35/35 passed。
- `amc-rust-helper-test`：131 项检查，覆盖 Cargo workspace、const/本地类型泛型实例、容器事实、trait object 拒绝和 rustc 布局 probe。
- rustc frontend 工作另行推进；本条只记录 ABIX 锁步。

## v0.3.3 — 2026-11-09

### 新增

- ABIX 跨语言 lease C ABI 的 AMC Host 实现：`abix_lease_registry`、`abix_lease_api` function table、module instance 同步查找、CLOSING/BUSY 状态和 draining 校验。
- `tests/interop/lease/`：C++ 契约测试以及 Rust/Zig owned-object wrapper，覆盖 acquire -> create -> destroy -> release、draining、重复 release 和 registry destroy。
- Zig -> Rust 接管 fixture：Zig 创建 object + lease，Rust cdylib 接管并执行 destroy -> release，Zig 完成最终 unregister。
- `amc-lease-interop-test`：使用同一 ABIX checkout 构建 provider、Host bridge 和 C++/Rust/Zig 消费者。
- 显式 `[[rust.expose]]` 交接：AMC 记录导出符号，并为普通 Rust 函数生成 `#[export_name = "<symbol>"] pub extern "C"` wrapper；`amc-rust-expose-test` 编译并调用生成的 wrapper。
- Rust ownership / error contract 交接：`[[owned]]`、`[[contract]]`、`[[error]]` 在 Rust 侧端到端验证；`amc-rust-contract-test` 编译 native provider，并检查 RAII 与 `Result` wrapper。

### 变更

- 对齐 ABIX v0.3.4（`AMC_ABIX_REF=v0.3.4`），这是 additive v0.3.3 surface 之上的 docs-only 锁步修正；不改变 STD 布局。
- `[export] symbols` 不再把普通 Rust 函数记录为 C ABI；需要显式使用 `[[rust.expose]]` 生成 wrapper。
- 修复 Rust 指针或数组拼写在多个签名中重复出现时产生的重复 TypeID。
- Rust 投影保留 `isize` / `usize`，并将 `c_long` / `c_ulong` 映射为 `core::ffi::c_long` / `c_ulong`，不再统一折叠为 `c_longlong`。
- Windows x64（`os=1`）现在默认 `c_long` / `c_ulong` 为 32 位；显式 `c_long_bits` 仍然优先。

### 修复

- `amc` 通过 PATH 调用（`argv[0]` 为裸名字）时，现在会从真实可执行文件所在目录查找 `amc-<language>`，而不是当前目录。安装后的工具不再报 "provider closed the response stream"。
- Windows：当 Zig 不可用时，expose interop 测试会跳过 Zig interface-proxy consumer，与已有的 Zig handle/STD consumer 跳过逻辑一致。

### 兼容性

- ABIX v0.4.0 对 `abix_optional` / `abix_result` / `abix_str` 的破坏性更新不属于本次发布。AMC v0.4.0 将执行锁步迁移并重新生成所有 artifact。

### 已知限制

- cross-target probe 仍为后续工作；Host layout probe 已稳定。
- `packed` / `transparent` / `union` 的 backend emission 延后到 v0.4.x/v0.5.0，与一级表示模型一起落地；v0.3.x 与 v0.4.0 只保留布局验证。

### 验证

- Linux：CTest 34/34 passed。
- `amc-boundary-contracts` 与 `amc-boundary-edges --strict`：passed。
- `amc-lease-interop-test`、`amc-rust-expose-test`、`amc-rust-contract-test`、`amc-rust-clong-test`：passed。
- `amc-provider-path-test`：passed。
- Install smoke：`cmake --install` 后通过 PATH 调用 `amc build`。
- Windows/macOS：passed（tag 前已验证）。

## v0.3.2 — 2026-11-07

### 新增

- 冻结 `amc.rust.semantic/1` adapter 契约，供未来 rustc helper 使用；覆盖 target、crate、types、fields、functions 和参数 ownership。
- `amc-rust-semantic-schema-test`：验证 sample document、未知可选字段和 required 字段失败。
- Rust 布局支持 `#[repr(transparent)]`、`#[repr(C, packed(N))]` 和 `#[repr(C)]` union。
- rustc probe 覆盖 transparent、packed(N) 和 union 布局。

### 变更

- v0.3.x 的 Rust 工作明确为 v0.4.0 rustc frontend 的过渡适配；完整 trait/generic/macro/Cargo 语义延后。
- Rust parser 对 `repr(transparent)` 做单字段布局校验。

### 已知限制

- advanced repr 只完成布局验证；C++/Rust/Zig backend 的 packed/union emission 尚未完整实现。
- `repr(transparent)` 尚未建模额外的零大小字段。
- cross-target probe、显式 `[[rust.expose]]` wrapper 交接和 error/ownership contract 交接仍属于后续 v0.3.x。

### 验证

- CTest：29/29 passed。
- `boundary --strict`：passed。
- `amc-rust-layout-probe-test`：passed。
- `amc-rust-semantic-schema-test`：passed。

## v0.3.1 — 2026-11-07

### 新增

- Rust FFI surface 读取 `[target]` 事实（`arch`、`os`、`abi`、`pointer_bits`、`endianness`，可选 `c_long_bits`），并记录到 ABI module。
- `amc-rust-layout-probe-test`：用生成的 rustc `size_of` / `align_of` / `offset_of!` probe 对比 AMC 布局。
- Rust parity fixture：pointer-sized primitive、fixed array、type alias、非默认 enum repr、packed struct。
- `repr(C, packed)` 布局与 rustc 对比验证。
- void 返回的 `extern "C"` 函数不再被跳过。
- 使用 `rustc --print cfg` 校验 Host target facts。

### 变更

- **Rust import 的破坏性变化：** Rust `.abic.toml` 现在要求 `[target]` 中提供 `pointer_bits`。旧配置需要补：

  ```toml
  [target]
  arch = 1
  os = 1
  abi = 1
  pointer_bits = 64
  endianness = "little"
  ```

- Rust 的 `pointer`、`isize`、`usize`、`c_long`、`c_ulong` 改为 target-aware；移除硬编码 8 字节假设。
- 项目版本、provider 版本统一到 `0.3.1`；MCP server 版本同步对齐。

### 修复

- `#[repr(C, packed)]` 的字段 offset 现在按 packed 计算；之前只降低整体对齐。
- `#[repr(C, packed)]` 布局与 rustc 对比验证。
- 返回 `()` 的 Rust 函数不再被静默丢弃。

### 已知限制

- layout probe 目前只覆盖 Host target；cross-target reflection 延后。
- `repr(C, packed)` 只完成布局验证；backend 的 packed emission 尚未实现，不作为完整投影能力宣传。
- `isize` / `c_long` 等 primitive alias 可能与 `i32` / `i64` 共享 ABI type；源拼写保留是后续工作。
- Windows x64 需要显式设置 `c_long_bits = 32`。
- trait / associated type / trait object / 复杂 lifetime / Cargo workspace 仍属于 v0.4.0。

### 验证

- CTest：28/28 passed。
- `boundary --strict`：passed。
- `amc-rust-test`：passed。
- `amc-rust-layout-probe-test`：passed。

## v0.3.0 — 2026-11-06

语义架构发布：semantic model、身份系统、模板、ABI lowering、C++/Rust/Zig 投影、错误契约、接口 proxy、cache 与 v0.3 基准基线。详见 `v0.3.0` tag。
