# AMC — ABI Meta Compiler

<p align="center">
  中文 · <a href="amc.md">English</a>
</p>

<details>

<summary>目录</summary>

- [配置](#配置)
- [命令](#命令)
- [结构化错误](#结构化错误)
- [其他工具](#其他工具)

</details>

AMC 是 ABIX 工具链入口：从语言 AST 提取 ABI、投影为 ABIX IR，并提供查看、比较、校验、生成与分发工具。

> **仓库：** AMC 是独立仓库 <https://github.com/Sukanle/AMC>。本页保留为工具链契约参考；文中相对路径均相对于 AMC 仓库根目录。AMC 优先使用已安装的 ABIX runtime package，找不到时自动拉取 ABIX 到 `dependencies/`。

```mermaid
graph TD
    A["AMC"] --> B["解析"]
    A --> C["生成"]
    A --> D["分析"]
    B --> E["ABIX IR"]
    C --> E
    D --> E
```

AMC 是可扩展工具链而非语言专用编译器：前端提取 ABI，ABIX IR 始终是统一表示。

## 配置

```toml
[package]
name = "math_api"
version = "1.0"

[[expose]]
output = "build/math_api.abix"
language = "cpp"
flags = ["-std=c++17"]
files = ["math_api.hpp"]
symbols = ["math::add", "math::Point"]

```

`symbols` 选择的是源码实体：列出 `math::add` 会导入 `add` 的所有重载。每个 ABI 条目保留源码名并单独记录 Clang mangled linker symbol；Rust 与 Zig 使用唯一生成名加该 symbol。

完整参考见 [`abic_zh.md`](../abic/abic_zh.md)。

## 命令

### `amc build`

```bash
amc build -c package.abic.toml [-B <build_dir>]
```

按配置运行前端、投影导出符号，写出 `.abix` 及 `.abix.meta` 索引 sidecar；后者还以 `[[config_source]]` 条目记录生效配置来源（`origin = "source" | "toml"` 及源位置）。

未显式配置 `[thunks].output` 的构建会在配置旁生成标准 `generated/abix/` 布局：`bridge.cpp`（或 `bridge.rs`）、内嵌 ABIX Metadata Region 的 `metadata.c`、`manifest.json` 以及 `.abix` 副本。把 `metadata.c` 按 C 编译并链接进生产者后，`amc metadata --from-elf` 可从二进制读取契约。详见 [`abic_zh.md`](../abic/abic_zh.md)。

C++ 前端默认 fail-closed：声明面里的 union、packed record、匿名 struct/union 成员、flexible array member 或字段名冲突会带 `file:line:column` 和原因终止构建。可用 `.abic.toml` 的 `[[ignore]] declaration = "<record>"` 显式接受；匹配不到的签字会产生警告。见 [`abic_zh.md`](../abic/abic_zh.md)。

C++ frontend 除头文件和源文件外，也接受 C++23 模块接口文件（`.cppm`/`.ixx`/`.cxxm`）作为输入。对于模块接口输入，只有处于导出上下文的声明才能被选择：`[[expose]].symbols` 中列出未导出的符号会直接报错，而不是静默记录。模块接口规则按翻译单元分别判断，因此混合的 `[[expose]].files` 列表仍允许选择头文件里的声明。同一 `[[expose]]` 的多个文件会合并到同一个 artifact，并跨翻译单元去重命名空间、类型和函数；`export import` re-export 与模块分区会把接口可达的声明纳入结果。被导入的模块和分区需要通过 `[[expose]].flags` 或 compile database 中的标准 Clang `-fmodule-file=<module>=<bmi>` 参数解析（分区用其分区模块 id，例如 `-fmodule-file=pkg:part=part.pcm`）。

### 实例化缓存

`amc build` / `amc verify` 可以复用之前生成的前端 artifact：

```bash
amc build -c package.abic.toml -B build --cache build/.amc-cache
```

也可以通过 `.abic.toml` 的 `[cache] dir = "..."` 指定。缓存 key 覆盖源码 digest、声明依赖、target 事实和 lowering 规则。快速路径 miss 返回 `not_found`；诊断模式会扫描 manifest 给出精确原因。多个 `amc` 进程使用进程唯一临时目录暂存 entry，再通过 rename 原子提交，因此构建系统可以安全地用多个实例共享一个缓存。

### plugin manifest

为带 `[plugin]` 策略的模块生成回答 `abix_plugin_query` 的 C 翻译单元；ABIX 的 loader 读这个符号，AMC 只负责写。

```bash
amc plugin manifest out/mod.abix --host out/kernel.abix -o amc_plugin.c
```

产物的可选 `PLUGIN_POLICY` section 携带 `[plugin]`、`[[requires]]`、`[[provides]]`；`.abix.meta` 为其镜像，供离线 reader 使用。`-c package.abic.toml` 可用配置覆盖 section（包名与版本必须一致）。宿主产物提供依赖名、证明每个所需接口并固定 capability id；有 `[[requires]]` 却读不到宿主是错误。生成物只 include `SKL/ABIX/Plugin/Manifest.h` 与 `SKL/AMC/Plugin/Extension.h`，`amc build` / `amc plugin manifest` 都是输入的纯函数。

### plugin check

把 ABIX 的加载期图规则前移到 CI，宿主安装前就能失败：

```bash
amc plugin check out/mod.abix \
    --search-dir out/plugins \
    --host out/kernel.abix \
    --build-id 0x… \
    --format diagnostics-json
```

校验 manifest 结构与容量、依赖存在、宿主模块版本区间、`abi_hash` pin、所需接口可证、同名异契约 capability、环、重复模块以及 `t4` BuildID pin。输出使用 `amc.diagnostics/1`，`code` 取 ABIX `PluginError` 名（`dependency_missing`、`version_mismatch`、`abi_mismatch`、`invalid_manifest`、`dependency_conflict`、`dependency_cycle`、`duplicate_module`、`capacity_exceeded`、`tier_mismatch`）。有 error 时 exit 1；不可读的搜索目录 / 候选只产生 warning，exit 0。

`--search-dir` 递归扫描 `*.abix`；`--host` 会加入候选集，否则按 `[plugin].host` 的文件名或依赖包名匹配。匹配到多个时报告而不是猜测。

### inspect / validate

```bash
amc inspect  file.abix      # 一行摘要
amc validate file.abix      # 结构与 hash 校验
amc inspect  libfoo.so      # 解码内嵌 Metadata Region
```

`validate` 还会重算函数签名、interface method 签名和 interface identity。过期或被篡改的签名会被拒绝，而不会作为 provider 自证值直接信任。

### query

```bash
amc query file.abix --type Foo --layout
amc query file.abix --function Foo::bar
amc query file.abix --compatible other.abix
amc query file.abix --type Foo --format json
```

`--type`/`--function` 支持精确名、`Owner::name`、子串或 `0x` TypeID。

### context

```bash
amc context file.abix --format llm
amc context file.abix --format json --no-names
```

类型/字段/函数以 `T0/F0/P0` 索引，交叉引用不再重复 128 位 hash。

### diff / compatibility

```bash
amc diff v1.abix v2.abix [-o report.abix]
amc compatibility v1.abix v2.abix        # ABI 不完全一致时退出 1
```

`diff` 与 `compatibility` 使用和 `verify` 相同的变更模型：类型/字段删除或新增、布局变化、函数签名变化和类型级字符串编码变化都会报告。`diff`/`verify` 在契约漂移时退出 1；`compatibility` 只在**二进制**断裂时退出 1。纯 `type_encoding_changed` 标注为 `layout-compatible, semantically breaking`：位布局与 call ABI 未变，所以 `amc compatibility` 通过，而 `amc diff`/`verify` 仍报告契约变化。`diff -o` 仍会写出 map-compatible 报告，但 map 只是 adapter 的输入，不是二进制兼容结论；真正需要映射时请使用 `amc adapter`。

### verify

```bash
amc verify -c package.abic.toml [-B <build_dir>]
amc verify contract.abix implementation.abix
amc verify contract.abix implementation.abix --format diagnostics
amc verify contract.abix implementation.abix --format diagnostics-json
amc verify --allow-unsupported-call-abi contract.abix implementation.abix
```

没有 call-ABI classifier 的目标（AArch64、RISC-V）默认以 `call_abi_unsupported` 失败。`--allow-unsupported-call-abi` 只放行纯 layout 校验，不声称 call 兼容。

`--format diagnostics` 输出 `file:line:column: error: ABI <kind> ...`（使用契约的 Source Origin），供编辑器/CI 使用。

`--format diagnostics-json` 输出统一的 `amc.diagnostics/1` schema：

```json
{
  "schema": "amc.diagnostics/1",
  "status": "error",
  "notes": 0,
  "warnings": 0,
  "errors": 1,
  "diagnostics": [
    {
      "severity": "error",
      "code": "abi_layout_changed",
      "stage": "verify",
      "message": "ABI layout_changed for demo::Widget",
      "file": "widget.hpp",
      "line": 12,
      "column": 3
    }
  ]
}
```

Pass、verify 与 build 诊断共用同一聚合模型；`--error-format json` 仍保持 `abix.error/1` 单错误信封。

verify 也会报告调用约定、call ABI、ownership 契约与 error boundary 漂移（`calling_convention_changed`、`call_abi_changed`、`ownership_changed`、`error_boundary_changed`）。这些是契约层变化：不进入 `TypeID`/`LayoutHash`，ownership/error 差异也不会被折叠进 layout 兼容性分类。 类型级字符串编码进入 `TypeID`，但不进入 `LayoutHash`/`CALL_ABI`；改变它报告 `type_encoding_changed` 并标记 `binary=compatible`，因此这对 artifact 仍可作为二进制替换，只是文本契约不同。 全局 `validation` 策略变化报告 `validation_changed`；它同样是代码生成策略，不是机器 ABI 事实，所以 `amc compatibility` 仍兼容，而 `diff`/`verify` 报告策略漂移。

call ABI 是独立的兼容维度。它的 digest 存在可选的 `CALL_ABI` section 中，以函数签名为键，包含寄存器/栈形状（sret、`this`、variadic、eightbyte 分类、vector 寄存器、spill slot、栈偏移与所需栈对齐）。数组必须携带显式 element TypeID；缺失时函数按 unsupported 处理，不再从源拼写猜测。它有意不并入 `signature_hash`：两个函数可以有相同的名义签名，但跨边界仍可能不可调用。`verify`、`diff` 和 `compatibility` 在记录缺失时会重新计算 digest，因此缺少 `CALL_ABI` 的 artifact 不会被当成自动兼容。

### bundle

把分发字节、`.abix` 镜像与 `.abix.meta` sidecar 打成确定性的 `.abixbundle`，或用外部签名信封做绑定校验：

```bash
amc bundle out/mod.so out/mod.abix out/mod.abix.meta --build-id 0x… -o dist/
amc bundle --verify dist/mod-<build_id>.abixbundle --signature out/mod.sig
```

容器原样保存字节：压缩或加密是分发方的事，不改变 AMC 记录的摘要。它携带三个互不替代的事实：

| 字段              | 覆盖范围                              |
| ----------------- | ------------------------------------- |
| `artifact_digest` | 载荷字节的 SHA-256（可能已加密/压缩） |
| `image_digest`    | 规范 `.abix` 镜像的 SHA-256           |
| `bundle_digest`   | 容器自身的 SHA-256，用于篡改检测      |

`--signature` 接受外部 signer 产出的 `abix.signature/1` 信封：

```json
{
  "schema": "abix.signature/1",
  "algorithm": "ed25519",
  "artifact_digest": "sha256:…",
  "image_digest": "sha256:…",
  "signature": "<opaque signer output>"
}
```

AMC 只校验**摘要绑定**（信封声明的正是这些字节），不实现签名算法、不管理密钥；宿主仍需调用 `abix_integrity_provider.verify(digest, signature)`。篡改后的 bundle、缺签名或摘要不符都 fail-closed。**hash 不是签名**：`bundle_digest` 只证明容器完整，不证明可信方签过名。

### `amc target`

打印产物（或二进制内嵌）记录的目标平台，或对期望目标做校验——是运行期 reader 校验的静态 / CI 侧对应入口。

```bash
amc target file.abix                                          # 描述
amc target file.abix --expect arch=1,os=1,abi=1,pointer_bits=64,endianness=1
amc target libfoo.so --expect arch=1 --format json
```

`platform` / `layout` / `calling_convention` **独立报告**；未知事实为 `unverifiable`，绝不降级为 `compatible`。任一被检查维度为 `incompatible` 时退出码为 `1`。

### `amc coverage`

导出面覆盖门禁：把编译产物真实导出的符号与 artifact 声明的面进行比较。`amc diff` 只能比较两个 `.abix`，因此“从未声明过”的符号——`[[expose]].files` 漏了整个头文件、`[[expose]].symbols` 漏了类型、忘了 `[[bring]]`——对它完全不可见。动态符号表才是“ABI 实际是什么”的基准。

```bash
amc coverage file.abix --binary libfoo.so
amc coverage file.abix --binary libfoo.so --binary libfoo_plugin.so --format json
amc coverage libfoo.so --binary libfoo.so --dwarf      # 声明与检查同一个二进制
amc coverage file.abix --binary libfoo.so --dwarf --layouts  # header 与二进制布局核对
amc coverage file.abix --binary foo.dll --pdb --layouts      # Windows：header 与 PDB 布局核对
```

| 选项            | 含义                                                                                    |
| --------------- | --------------------------------------------------------------------------------------- |
| `--binary`      | 要检查的二进制（可重复）。支持共享库、可执行文件、可重定位对象与 `.a` 归档              |
| `--format`      | `text`（默认）或 `json`（`abix.surface/1`）                                             |
| `--dwarf`       | 读取 `.debug_info` 中带 linkage name 的函数；C 函数回退到 `DW_AT_name`（需 `-g`）       |
| `--pdb`         | 读取 PE/COFF 镜像引用的 Windows PDB 中的 public 函数符号                                |
| `--pdb-path`    | 从指定 PDB 读取，而不是镜像引用的那个；隐含 `--pdb`                                     |
| `--layouts`     | 把声明的 record/alias/enum 布局与调试信息比较；隐含 `--dwarf` 与 `--pdb`（需 `-g`/PDB） |
| `--include-std` | 保留 `std::` / `__gnu_cxx::` / `__cxxabiv1::` 符号，而不是当作工具链实例化忽略          |
| `--ignore`      | 丢弃原始名或 demangle 名包含该子串的符号（可重复）                                      |
| `--strict`      | 声明的函数在二进制中不存在，或声明的 record 没有调试定义（`--layouts`）时也返回失败     |
| `--allow-empty` | 接受完全没有导出函数的二进制（否则门禁返回 `2`）                                        |

证据来自 `.dynsym`（`dlsym` 能看到的集合），并用 `vtable` / `typeinfo` 符号作为类型证据。已声明的类型覆盖其成员，因此声明了 `ns::Foo` 时不会报告 `ns::Foo::bar`。前端记录了 mangled `Function.symbol` 时按它匹配。`--dwarf` 还会读取带 linkage name 的函数；C 函数没有 linkage name 时回退到 `DW_AT_name`，因此 `-fvisibility=hidden -g` 的 C 库仍然可检查。`--pdb` 读取 CodeView PDB 中的 `S_PUB32` 函数符号，是 Windows 侧的对应物：没有 `/DEBUG` 构建的 DLL 没有函数证据，门禁会 fail-closed。PDB public symbol 是 linker 可见集合，因此 DLL 未导出的外部函数仍会被报告；provider 内部 helper 请用 `--ignore` 过滤。

报告区分：

- **undeclared** —— 二进制导出、artifact 未声明。这是门禁要抓的漂移，返回 `1`。
- **missing** —— artifact 声明、二进制中未观察到。属于信息项：inline 或从未发射的函数会落在这里；`--strict` 时同样失败。

门禁退出码：covered 为 `0`，drift 为 `1`，二进制完全没有导出函数而 artifact 声明了函数时为 `2`（`no-evidence`）。`no-evidence` 是 fail-closed：hidden visibility、路径写错或 stripped 共享库不能被报告为 covered。只有确实预期空导出面时才使用 `--allow-empty`。`--strict` 还会把声明但未观察到的函数或 record 变成 `drift`。

类型证据只来自 `vtable` / `typeinfo`。二进制没有这类证据时，文本显示 `covered=n/a`，而不是暗示所有声明类型都失败；布局比较请使用 `--layouts`。

加 `--layouts` 时，源码声明的每个 record、alias、enum 都会与 DWARF 或 CodeView/PDB 定义比较：字节 size、字段 offset、字段宽度、bit-field 宽度与绝对 bit offset，以及 `.debug_info` 中存在时的 `DW_AT_alignment`。这正是抓“header 与已交付二进制不一致”的检查：

```bash
amc coverage libz.abix --binary libz.so --dwarf --layouts
amc coverage foo.abix --binary foo.dll --pdb --layouts
```

```text
  layouts: declared=2 compared=2 matched=2 mismatched=0 missing-debug=0
    layout: Widget  header=8 dwarf=8  OK
    layout: Bits    header=8 dwarf=8  OK
```

不一致时返回 `1`，并指出具体字段：

```text
    layout: Widget  header=8 dwarf=16  MISMATCH
      size: artifact=8 dwarf=16
      field value: width artifact=4 dwarf=8
```

观测到的 size 会按来源标注：`.debug_info` 为 `dwarf=`，PDB 为 `pdb=`。两者都没有的二进制不算 mismatch：这些 record 会计入 `missing-debug`，结果保持 `covered (layouts unverified)`。`--strict` 会把它变成失败，因此 CI 可以要求布局门禁必须提供 `-g` 构建或随包 PDB。`--layouts` 隐含 `--dwarf` 与 `--pdb`；每个 reader 只处理自己认识的二进制格式，因此同一条命令同时适用于 ELF 与 PE/COFF。PDB 布局来自 TPI 类型流，覆盖字节 size、字段 offset、字段宽度以及 bit-field 宽度/offset；CodeView 没有 alignment 属性，因此只有 DWARF 提供 `align` 时才比较。显式 `--pdb-path` 加载失败属于 I/O 错误；自动发现的 PDB 缺失则按“缺少调试信息”报告。

变量不在 `.abix` 模型中，因此数据符号除类型证据外都会被忽略。当 artifact 输入是内嵌 Metadata Region 的二进制时，声明面从该 region 读取。

与 `amc verify` 互补：coverage 回答“二进制里的东西是否都声明了”，`verify` 回答“声明的契约是否变了”。

### generate

```bash
amc generate file.abix -l cpp  -o generated.hpp
amc generate file.abix -l rust -o generated.rs
amc generate file.abix -l zig  -o generated.zig
amc generate file.abix -l lua  -o aue_contract.hpp
amc generate file.abix -l lua  -o conformance.lua
amc generate file.abix -l lua --lua-ffi -o gen-lua
```

`-p/--provider` 选择投影切片：`full`（默认，旧行为）投影全部导出 ABI 条目；`iwyu` 需要 `-c consumer.abic.toml`，只投影 `[[expose]].files` 中显式 `bring` 标记（`[[amc(bring)]]` / `[[abix(bring, ...)]]`）的声明。`iwyu` 投影不会自动补齐签名依赖类型，且目前只支持 `-l cpp`（`-l rust` / `-l zig` 明确报错）。

Lua projection 生成 Aue 消费的 `aue::Contract`（见 `packages/aue/README.md`）：函数 entry 与 record field descriptor。L1 在注册时一次性预构建 name → entry 索引，record metatable 通过预构建的 offset 索引访问字段；不支持的字段类型保持不可访问，而不是猜测编码。

`--lua-ffi` 改为写出 `amc_lua_ffi.lua`：供 LuaJIT 消费者直接 `dofile`/`require` 的模块，面向消费者不拥有的 C ABI，是 Rust / Zig 投影在 Lua 侧的对应物。它包含已声明 record 与自由函数的 `ffi.cdef` 文本、加载时把 `ffi.sizeof`/`ffi.offsetof` 与 artifact 布局对比的校验（C++ 生成的 `static_assert` 头在运行时的对应物）、为每个 `abix_span_*` 记录生成的借用视图 helper，以及 `load(path)`——后者会拒绝缺少已声明符号的库。FFI 无法精确描述的聚合（位域、vptr、未建模字段）保留为字节块；非 C 调用约定或参数类型无法拼写时，函数被跳过并留下注释，而不是猜测。

C++ provider 在写出 `amc_generated.hpp`（projection）和 `amc_generated.cppm` 的同时，会在同目录生成 `amc_abi_check.hpp`；当 artifact 携带 exposed handle 类时还会生成消费者侧类投影 `amc_class_projection.cppm`（模块 `skl.amc.generated.<package>.classes`，保留类形状并在 C ABI thunk 之上完成标准类型转换与 fallback 异常重抛）。C ABI 导出条目（linker symbol 等于规范名的函数，例如 `[[cpp.bring]]` wrapper 或 `extern "C"`/export 函数）还会生成消费者侧调用包装：私有 `_amc_extern` 命名空间中的原始 `extern "C"` 声明，以及 `skl::amc::generated::<package>` 下转调它的类型化 inline 函数。`.hpp` 投影为所有 C ABI 导出生成包装；`.cppm` 模块投影只生成自包含的 primitive 签名，因为它看不到未纳入模块的 native record 声明。`amc_generated.cppm` 是 C++23 模块接口投影，导出 `skl.amc.generated.<package>`（package 段会被规范化为 C++ 标识符）并 re-export projection 用到的 ABIX 模块；模块消费者可以直接 `import` 它，不必再手写头文件包含和 ABIX 模块 import。`amc_abi_check.hpp` 把 layout 漂移转化为编译器/clangd 的普通诊断，无需 clangd 插件：

```cpp
#include "my_native_types.hpp"   // 声明 ns::Foo
#include "amc_abi_check.hpp"     // static_assert sizeof/alignof/offsetof/字段宽度
```

该检查头需在它引用的 native 声明**之后**包含。它为每个 ABIX 名字是合法 C++ 限定名的类型断言 `sizeof`、`alignof`、逐字段 `offsetof` 以及逐字段**宽度** （`sizeof(static_cast<T *>(nullptr)->field)`）；因此插入字段这类漂移会在包含处被报告，而不是等到运行时。宽度断言能捕获"字段改成另一种不同大小的类型、但后续 offset 与总大小都没变"的情况——这是 offset 检查漏掉的、LayoutHash 比较的一部分。位域（`offsetof`/`sizeof` 对其未定义）与 AMC 隐式命名的类型（`struct Foo *`、匿名 enum）会被跳过。

Rust provider（`amc-rust`）写出 `amc_generated.rs`：`#[repr(C)]` 聚合类型、`extern "C"` 声明、`ABIX_*` 关联常量，以及 `const _: () = assert!(...)` 形式的 size/align/offset 检查。C-ABI 标量按其 ABI 归一化的 primitive identity 投影为 `core::ffi::c_*` 别名（`c_int`、`c_double` 等），而不是固定宽度拼写——别名本身编码了目标的 C ABI。Rust provider 直接读取语言 IR，因此 `[[expose]] language = "rust"` 可从 `.rs` 文件解析 `#[repr(C)]` struct/enum 与 `extern "C"` 函数，且不需要编译 flag。

Zig provider（`amc-zig`）是**仅后端**的同 IR 消费者：`amc generate -l zig` 写出 `amc_generated.zig`，包含 `extern struct` 类型、`extern fn` 声明、`[*c]` 有类型指针以及 `comptime` 的 `@sizeOf` / `@alignOf` / `@offsetOf` 断言。它不引入任何 Zig 专属模型，因此驱动 Rust 投影的同一份 `.abix` 也能驱动 Zig 投影；见 `tests/interop/`，两个消费者链接同一个原生库。

### 语言 provider

```bash
amc --list-languages              # cpp、lua、rust、zig
amc --describe-language rust      # rust frontend backend protocol=jsonl-v1
amc --describe-language zig       # zig backend protocol=jsonl-v1
```

语言列表与描述来自 `providers.toml`，构建时复制为 `amc` 旁边的 `amc-providers.toml`。`AMC_PROVIDERS_FILE` 可覆盖 manifest 路径；每个条目声明语言、可执行文件、角色、协议和可选 feature 集。`AMC_DEFAULT_PROVIDERS_FILE` 是编译进 driver 的源码树回退路径；`cmake --install` 会把 `amc`、各 provider 与 manifest 一起安装到 `bin` 目录。

每个 `amc-<language>` 可执行文件都是独立 provider；`amc` 依据 manifest、`.abic.toml` 的 `language` 字段或 `generate` / `frontend` 的 `-l` 选择对应 provider。新增语言只是一个独立的 provider 进程，不改变 ABIX IR——见 [`LANGUAGE-PLUGIN.md`](https://github.com/Sukanle/ABIX/blob/main/.agents/LANGUAGE-PLUGIN.md)。

provider 使用 `amc.provider/1` JSONL 协议：`HELLO`/`READY`、`QUERY_CAPABILITIES`、`DESCRIBE`、用于 frontend 提取的 `ANALYZE`，以及用于 backend 投影的 `PROJECT`。driver 会关联 `id`、校验能力广告、把 capability stderr 采集为 `diagnostics`，并支持 `CANCEL` 与 `AMC_PROVIDER_TIMEOUT_MS`（未设置时禁用）来处理卡住的 provider。

### metadata

```bash
amc metadata file.abix -o region.abixmeta [--no-names] [--build-id 0x...]
amc metadata --verify region.abixmeta
amc metadata --from-elf libfoo.so --format json
amc metadata file.abix --lookup-export 0X<32 hex> [--name <canonical>] [--format json]
```

`--lookup-export` 按 128-bit signature hash 在 region 的扩展 kind 13（C ABI 导出表）中查找；`--name` 校验规范名并用于消解哈希碰撞。退出码：`0` 找到，`1` 未找到，`2` 歧义（多个完整匹配）；去掉 names 的 region 上带 `--name` 查找会 fail-closed。

### publish / fetch

以 ELF GNU BuildID 为 key 的本地 symbol server：

```bash
amc publish libfoo.so --root ~/.abix/symbols
amc publish file.abix --root ~/.abix/symbols --build-id 0x...
amc fetch libfoo.so -o libfoo.abixmeta
amc fetch --build-id 0x... -o libfoo.abix
```

目录：`{root}/{build_id[0:2]}/{build_id[2:]}.{abix|abixmeta}` 及 `.meta`。远端 fallback 尚未实现。

## 结构化错误

```bash
amc validate missing.abix --error-format json
```

```json
{
  "schema": "abix.error/1",
  "error": {
    "code": "AMC-IO",
    "category": "io",
    "domain": "0x1003000000000001",
    "value": 3,
    "stage": "read_abix",
    "message": "cannot open input: missing.abix",
    "file": "missing.abix",
    "detail": null
  }
}
```

命令带 `--format json` 时错误也切到 JSON。

可选的 `domain` / `value` 字段携带 AMC 错误类别的稳定 EPCD 身份；旧消费者可以忽略，`code` / `category` / `stage` / `message` 保持稳定。

## L3 适配

显式所有权、回调、命名错误和 handle-shaped interface 示例见 [l3-adaptation.md](l3-adaptation.md)。

## 能力发现

AMC 能从源码证明哪些能力、从已编译模块能发现哪些信息，以及过期 lowering sidecar 如何被拒绝，见 [capability-discovery.md](capability-discovery.md)。

## 其他工具

| 工具                        | 用途                                                                                             |
| --------------------------- | ------------------------------------------------------------------------------------------------ |
| `amc-cpp`                   | C++ 前端/后端 provider（JSON-lines IPC）                                                         |
| `amc-rust`                  | Rust 前端/后端 provider（JSON-lines IPC）；链接 LLVM Support 处理文件系统/IO，但不使用 Clang AST |
| `amc-zig`                   | Zig 仅后端 provider（JSON-lines IPC）；消费同一份 IR，链接 LLVM Support 处理文件系统/IO          |
| `amc-dump`                  | `.abix` 原始 dump（text/JSON）                                                                   |
| `amc-mcp`                   | MCP server；可把多个 artifact 索引成 ABI 知识库（见 [MCP_zh.md](../ai/MCP_zh.md)）               |
| `plugins/LLDB/lldb_abix.py` | LLDB 的 `abix` 命令；转调 `amc`，调试器里不再有第二份 `.abix` 解析器                             |
| `abix-conformance`          | Aue L0/L1 差分运行器（有 Lua 时构建）                                                            |
