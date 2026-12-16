# WASM 投影（v0.5.x）

<p align="center">
  <a href="README.md">English</a> · 中文
</p>

WASM 是一种 **ABIX contract profile**，而非 ABIX 目标平台，也不是 32 位 AMC 目标平台。宿主 `.abix` 负责维护 `target.pointer_bits = 64`；而 guest 仅在 bridge 内部以 `wasm32` 的形式存在。

```text
.abix (64-bit host ABI)
  └─ wasm profile (canonical value ABI)
       ├─ guest SDK (wasm32)
       └─ host bridge (native 64-bit, marshalling)
```

## 命令

```bash
# contract + Rust guest + runtime-agnostic bridge (default)
amc generate fixture.abix -l wasm -o out/wasm

# C guest SDK
amc generate fixture.abix -l wasm --wasm-guest c -o out/wasm

# AssemblyScript and TypeScript helper
amc generate fixture.abix -l wasm --wasm-guest assemblyscript --wasm-guest typescript -o out/wasm

# every guest SDK
amc generate fixture.abix -l wasm --wasm-guest all -o out/wasm

# only the sidecar
amc generate fixture.abix -l wasm --wasm-contract-only -o out/wasm

# optional WAMR reference adapter demo (not an AMC dependency)
amc generate fixture.abix -l wasm --wasm-runtime wamr -o out/wasm

# declare a required capability in the manifest
amc generate fixture.abix -l wasm --wasm-capability world.read -o out/wasm
```

输出结果：

```text
out/wasm/
  fixture.wasmcontract.json
  guest/rust/amc_wasm.rs
  guest/rust/Cargo.toml
  # selected by --wasm-guest c / assemblyscript / typescript / all:
  guest/c/amc_wasm.h
  guest/c/amc_wasm.c
  guest/assemblyscript/amc_wasm.ts
  guest/assemblyscript/asconfig.json
  guest/assemblyscript/package.json
  guest/typescript/amc_wasm.d.ts
  guest/typescript/amc_wasm.js
  guest/typescript/package.json
  bridge/amc_wasm_bridge.h
  bridge/amc_wasm_bridge.cpp
  bridge/amc_wasm_runtime.h
  bridge/amc_wasm_runtime.md
  bridge/amc_wasm_manifest.json
  # only with --wasm-runtime wamr:
  bridge/amc_wasm_wamr.cpp
```

该 guest crate 的构建依赖包括：

```bash
rustup target add wasm32-unknown-unknown
cargo build --manifest-path out/wasm/guest/rust/Cargo.toml --target wasm32-unknown-unknown
```

## guest SDK

`--wasm-guest` 具有可重复性，其默认值为 `rust`；仅会写入选定的 guest 目录。`all` 会选择 `rust`、`c`、`assemblyscript` 和 `typescript`。所有 SDK 均基于相同的 `.wasmcontract` 生成，因此其 contract id、feature mask 以及 function id 完全一致。

| guest 类型     | 文件列表                                                            | 用途                                                                                                                                                                                                                                                |
| -------------- | ------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Rust           | `guest/rust/amc_wasm.rs`, `Cargo.toml`                              | 完整的 guest SDK；针对 `wasm32-unknown-unknown` 进行构建。                                                                                                                                                                                          |
| C              | `guest/c/amc_wasm.h`, `amc_wasm.c`                                  | 专为 Clang `--target=wasm32` 设计的 freestanding C guest SDK；不包含 libc，且具有固定的静态输入/输出缓冲区（默认为 64 KiB）。                                                                                                                       |
| AssemblyScript | `guest/assemblyscript/amc_wasm.ts`, `asconfig.json`, `package.json` | 带类型的 AssemblyScript guest；由 `asc` 编译为 wasm32 格式。                                                                                                                                                                                        |
| TypeScript/JS  | `guest/typescript/amc_wasm.d.ts`, `amc_wasm.js`, `package.json`     | 带类型的宿主端/AI 辅助工具，同时包含 ESM codec。它并非 JavaScript guest 运行时；需提供 `transport.call(funcId, input)` 实现。运行在 V8（Node/Deno）上：codec 使用 `TextEncoder`/`TextDecoder` 与 `BigInt` DataView，而 QuickJS-ng 0.18 不提供这些。 |

C SDK 会导出一个默认的 weak `on_event`；您可以在自己的 guest 中对其进行重写。该 SDK 使用 `AMC_WASM_BUFFER_SIZE`（默认为 `64 * 1024`）作为 canonical 输入/输出区域，且从不调用 `malloc`。

TypeScript 辅助工具与传输协议无关：

```js
import { createAmcWasm } from "./guest/typescript/amc_wasm.js";
const api = createAmcWasm({
  call(funcId, input) {
    /* your host bridge */
  },
});
const result = api.wasm_add(2, 3);
```

## 安全子集（v0.5.x）

允许的内容：

- `bool`、`i8/i16/i32/u8/u16/u32`、`i64/u64`、`f32/f64`、enum；
- UTF-8 字符串**参数**；
- 元素为标量或 flat POD 的 span**参数**；
- flat 标量 POD 记录；
- 不透明的 handle（`u64`）；
- 接口（一个接收者 handle 加上标量/POD 签名）；
- 一个同步的 `on_event` 导出；
- `async-events`： `abix_wasm_on_event_ex` / `on_async` / `on_cancel` 条目以及 bridge 任务队列；
- `shared-memory`： `abix_wasm_shared_span` 描述符以及 bridge 共享缓冲区表；
- `nested-records`：嵌套 POD record、固定数组与 `abix_optional<T>` 字段；
- `wasm64`：实验性的 64 位 guest 指针宽度（WAMC-15）。

禁止的内容：

- 宿主指针/引用/`size_t`；
- STL 类型及分配器；
- union、bitfield、vtable、函数指针；
- 返回字符串或 span（v1 只 copy-in，不 copy-out）；
- owned view；
- 非 UTF-8 字符串；
- 跨边界传递的异常/panic/RTTI；
- record 内的指针、字符串与 span；
- 未选择 `--wasm-feature wasm64` 时的 wasm64。

## 记录形状（WAMC-14）

通过 `--wasm-feature nested-records` 选择。该 feature 属于 `wasm_contract_id`，新增三种可叠加形状；flat POD record 的编码不变。

- **嵌套 POD record**：字段按声明顺序内联编码。嵌套 record 拥有自己的 `types[]` 条目；父字段引用其 `type_id`。
- **固定数组**：`T[N]` 编码为恰好 `N` 个元素，无 header，按元素顺序 packed。`canonical_size = N * canonical_size(T)`。
- **Optional**：`abix_optional<T>` 编码为 `u32 discriminant`（`0 = None`，`1 = Some`）、必须为 0 的 `u32 reserved`，随后是 value。value 从 canonical offset 8 开始；`canonical_size = 8 + canonical_size(T)`。消费方必须拒绝 0/1 之外的 discriminant 或非 0 的 reserved。

数组与 optional 在 sidecar 中用合成 `fields` 表示（数组下标 `[0]`...， optional 的 `discriminant`/`reserved`/`value`），因此现有 `type_id`/`canonical_size`/`fields` schema 仍然有效。record 可以包含嵌套 record、数组和 optional；数组/optional 的元素只能是标量或 POD record，不能是另一种动态形状。record 内的指针、字符串和 span 仍然拒绝。

## Bridge 与运行时

`bridge/amc_wasm_bridge.h/.cpp` 具有 runtime-agnostic，具体表现为：

- 小端序的 canonical region 复制操作；
- 通过排序后的 contract 函数索引进行函数调度；
- handle 表 `u64 = (generation << 32) | slot`；
- capability mask 与 required-capability gate 机制；
- EPCD `{domain, value, reserved}` 错误映射；
- 对偏移量、长度及输出容量的边界检查；
- 用于 `async-events` 的异步任务队列（`submit_event` / `poll_event` / `cancel_task` / `expire_tasks`）；
- 用于 `shared-memory` 的 shared-buffer generation 表（`create_shared` / `validate_shared` / `shared_data` / `release_shared`）。

AMC 不会嵌入、提供特定厂商的 WebAssembly 运行时，也不会对其进行沙箱隔离。宿主系统负责实现生成的 `bridge/amc_wasm_runtime.h`（`RuntimeAdapter`），并嵌入 WAMR、wasmtime、wasm3 或其自身的运行时。详情请参阅 [runtime-adapter_zh.md](runtime-adapter_zh.md)。

可选的 `--wasm-runtime wamr` 输出内容仅为**参考演示**，并非必需依赖项。最终采用的运行时仍由宿主系统自行决定。

## 异步事件 (WAMC-12)

通过 `--wasm-feature async-events` 进行选择。guest 程序保留同步的 `on_event`，同时还会导出 `abix_wasm_on_event_ex`、`abix_wasm_on_async` 和 `abix_wasm_on_cancel`；在 guest 程序进行覆盖之前，生成的默认实现会返回 `0`。

bridge 程序拥有一个主线程的任务队列：

```cpp
const uint64_t task = bridge.submit_event(event_id, payload, payload_len, timeout_ms, now_ms);
amc_wasm::Event event;
std::vector<uint8_t> payload;
if (bridge.poll_event(event, payload, now_ms)) { /* invoke the guest entry */ }
bridge.cancel_task(task);
bridge.expire_tasks(now_ms);
```

`timeout_ms == 0` 表示没有超时设置。`expire_tasks` 用于标记已过期的任务为失败状态，从而不会将其传递出去；在传递之前会先检查是否已取消。宿主程序负责决定由哪条线程处理队列中的任务，以及如何处理任务失败的情况。

## 共享内存（WAMC-13）

通过 `--wasm-feature shared-memory` 进行选择。一个 shared span 即为 16 字节的 `abix_wasm_shared_span` 描述符（`offset`、`len`、`flags`、`generation`）。Bridge 负责管理 generation 表：

```cpp
const uint32_t generation = bridge.create_shared(offset, len);
amc_wasm::SharedSpan span{offset, len, amc_wasm::kSharedSpanFlagShared, generation};
uint32_t len = 0;
const uint8_t* view = bridge.shared_data(memory, span, len); // no copy
bridge.release_shared(generation);
```

`Memory::data(ptr, len)` 代表可选的零拷贝视图。若运行时无法提供稳定的 guest 内存指针，则会返回 `nullptr`，此时相关 shared span 会进入 fail-closed 状态。Bridge 会拒绝处理过期的 generation、不匹配的偏移量/长度、越界区域以及 `flags != shared`。在重新使用或卸载 guest 缓冲区之前，必须先释放对应的 generation。

Sidecar 会宣告该功能，并写出空的 `shared_spans` / `tasks` 数组；目前 AMC 尚无源级 buffer/task 清单。带类型的 shared span 参数使用扁平的 `abix_wasm_shared_span` 结构，因此其元素类型由函数契约固定。

## 验证与差异对比

```bash
amc verify --wasm-contract host.wasmcontract.json guest.wasmcontract.json
amc diff host.wasmcontract.json guest.wasmcontract.json
amc diff --format json host.wasmcontract.json guest.wasmcontract.json
```

- `wasm_contract_id` 即为 load gate，若存在不匹配将直接被拒绝。该标识符涵盖了 feature mask 以及 `guest_pointer_bits` 的信息，因此旧版的 v0.5.x 格式标识符永远无法通过验证。
- 发生在 WASM-safe 子集之外的变更（如宿主 ABI、包结构或无关类型）不会改变 contract id，也不会被报告。
- 发生在子集内的变更会触发 `wasm_contract_changed` 的报告，同时还会报告针对各个实体的稳定代码（`wasm_function_added`、`wasm_type_changed` 等）；若涉及feature 集合的变更，则还会报告 `wasm_feature_changed`。

## 版本相关信息

| 信息项                  | 值                                                                                                                                       |
| ----------------------- | ---------------------------------------------------------------------------------------------------------------------------------------- |
| `wasm_profile_version`  | `100000`（ABIX 0.1.0 packed 版本）                                                                                                       |
| `wasm_contract_version` | `100000`                                                                                                                                 |
| `features`              | 默认为 `["copy-in-out"]`；也可选择 `shared-memory`、`async-events`、`nested-records`、`wasm64`；已排序，属于 `wasm_contract_id` 的一部分 |
| `guest_pointer_bits`    | `32`                                                                                                                                     |
| `.abix` 格式            | `400000`                                                                                                                                 |
| `target.pointer_bits`   | `64`                                                                                                                                     |

## ABIX 0.6.0 contract 身份

ABIX 0.6.0 将 WASM feature mask 与 guest 指针宽度纳入 `wasm_contract_id`：

```text
profile || contract || features(u32be) || guest_pointer_bits(u32be) || body
```

因此 sidecar 必须携带排序后的 `features` 数组，load gate 是对完整身份调用 `abix_wasm_check_contract`。`wasm_profile_version` 与 `wasm_contract_version` 仍为 `100000`；仅版本号相同并不能证明兼容。

## wasm64 评估（WAMC-15）

通过 `--wasm-feature wasm64` 选择。它是 **guest feature**，不是 ABIX target：`guest_pointer_bits` 变为 `64`，feature bit 进入 `wasm_contract_id`，宿主 artifact 的 `target.pointer_bits` 仍为 `64`。

限制与状态：

- canonical offset/length 仍为 `u32`；canonical region 仍受 `UINT32_MAX` 限制；
- bridge 的 `Memory` 接口仍使用 `u32` offset，因此 wasm64 运行时必须把 guest region 映射到该地址空间，或提供等价的 offset 映射；
- 生成的 SDK 为实验性：C SDK 可用 `clang --target=wasm64-unknown-unknown` 编译；Rust `wasm64-unknown-unknown` 取决于已安装工具链；AS/TS 仍是宿主侧/类型化 helper；
- `amc generate` 会输出 `wasm.wasm64.experimental`，且绝不会默认选择 wasm64。

## 评估报告（WAMC-16/17）

- [Python / JavaScript guest 路径](python-js-paths_zh.md)：Pyodide、MicroPython、RustPython、QuickJS、Javy 与 sidecar 对比；这是评估，不代表官方 Python/JS guest 支持。
- [Component Model / WIT 对齐](component-model-wit_zh.md)：canonical ABI 对比、adapter 方案，以及为什么 WIT 不是 v0.6.0 的 wire format。

这两份报告的中文版本已补齐；其余 WASM 文档也保持 `_ZH` / `_zh` 版本。

## 局限性

- `amc generate` 会生成 `copy-in-out`、`shared-memory`、`async-events`、`nested-records` 以及实验性的 `wasm64`；wasm64 绝不会默认启用。
- AS/TS helper 目前把固定数组与 optional 表示为合成 record class（`int_3_`、`abix_optional_i32`）；Rust 使用 `[T; N]` / `Option<T>`，C 使用生成的结构体。
- 生成的异步事件条目均为默认的占位内容，guest 程序必须对其进行重写。由于 AMC 目前尚无源级 manifest，sidecar 中的 `shared_spans` / `tasks` 数组为空。
- shared span 需要运行时适配器实现 `Memory::data`；若无该功能，shared span 会直接进入 fail-closed 状态，而无法实现数据复制。
- 缺少 PLATFORM 部分的旧版 `.abix` 文件会报告 `pointer_bits = 0`；分类器会将其视为 64 位宿主，并生成 `wasm.target.pointer_bits_unknown`。
- `size_t` 在 ABI 层面与 `u64` 完全一致，因此仅凭其本身无法与 `.abix` 区分开来。
- 联合类型的检测是基于字段偏移量重叠的启发式方法。
- 在 v1 版本中，字符串/span 类型的返回值会被拒绝；copy-out 功能则是 v0.6.0 版本新增的。
- WAMR 示例并非由 AMC 构建，也不在默认的持续集成流程范围内。
- C 语言 guest SDK 使用固定的静态缓冲区且不包含分配器；对于较大的 payload，需要更大的 `AMC_WASM_BUFFER_SIZE` 空间。
- TypeScript 辅助工具仅为宿主端的编解码/类型封装层，并非 JavaScript guest 运行时。
- AssemblyScript 的编译需要 `asc` 工具链；若该工具链缺失，默认的持续集成流程将跳过编译步骤。
