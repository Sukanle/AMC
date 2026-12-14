# WASM 运行时适配器

<p align="center">
  <a href="runtime-adapter.md">English</a> · 中文
</p>

`amc generate -l wasm` 用于生成 ABIX bridge 核心，而非 WebAssembly 运行时。宿主负责选择运行时（WAMR、wasmtime、wasm3、解释器或宿主自带的运行时），并通过 `bridge/amc_wasm_runtime.h` 将其连接起来。

## Contract

```cpp
struct RuntimeAdapter {
    void* user;
    int (*instantiate)(void* user, const uint8_t* wasm, size_t size, Memory** memory);
    int (*register_natives)(void* user, GuestAbi* abi);
    int (*on_event)(void* user, uint32_t event_id, uint32_t payload_ptr, uint32_t payload_len);
    void (*unload)(void* user);
};
```

宿主必须执行以下操作：

1. 实例化 guest `.wasm`，并返回一个 `Memory` 视图；
2. 在 `env` 导入模块下注册 `GuestAbi::call`、`GuestAbi::release` 和 `GuestAbi::capability`（包括 wasm 签名 `(iiiiiii)i`、`(I)i`、`(ii)i`）；
3. 调用 guest 的 `on_event` 导出函数；
4. 卸载相关资源并使对应的 handle 失效。

`Memory` 提供了 `read(ptr, len)`、`write(ptr, data, len)` 和 `write_u32(ptr, value)` 这些功能。对于 `shared-memory`，它还提供一个可选的、无需复制数据的 `data(ptr, len)` 视图；若返回 `nullptr`，则相关的 shared span 会进入 fail-closed 状态。所有的偏移量与长度都会由宿主运行时进行验证，而 bridge 则会对 canonical region 及输出容量进行边界检查。

## Load gate

guest 身份由四个 `u32` 字段以及 contract id 组成，而不仅仅是两个版本号：

```c
typedef struct abix_wasm_identity {
    uint32_t profile_version;   /* 100000 */
    uint32_t contract_version;  /* 100000 */
    uint32_t features;          /* sorted feature mask */
    uint32_t guest_pointer_bits;/* 32 unless the wasm64 feature is set */
    abix_wasm_hash128 contract_id;
} abix_wasm_identity;
```

在分发之前，宿主会根据 sidecar / manifest 构建预期的身份，再根据已加载的 guest 构建实际身份，随后调用 `abix_wasm_check_contract(expected, actual)`。宿主必须支持 guest 声明的每一个 feature；如果存在未知 feature、与 `guest_pointer_bits` 不符的 `wasm64` 位，或是 contract id 不匹配，都将导致加载失败（`ABIX_WASM_UNSUPPORTED_FEATURE` / `ABIX_WASM_CONTRACT_MISMATCH`），而非运行时回退机制。AMC 的 `parse_wasm_contract_json` 使用相同的加载门禁机制，且绝不会为缺失的 `features` 数组设置默认值。

## Bridge 核心

生成的 `Bridge` 包含以下内容：

- handle 表：`u64 = (generation << 32) | slot`、所有者以及 capability mask；
- 必需 capability：每个 `amc_wasm_call` 都会检查 manifest 中列出的必需 capability 集合；
- EPCD 错误：由 `{domain: u64, value: i32, reserved: u32}` 处理；
- 通过 `func_id = sorted contract function index` 进行调度。

宿主提供 `HostApi { void* user; Dispatch dispatch; }`，而 `Dispatch` 会在此处写入 canonical 输出内容或 EPCD 错误信息。

## 异步事件与共享内存

在 `async-events` 模式下，bridge 负责管理 `submit_event` / `poll_event` / `cancel_task` / `expire_tasks`。宿主决定由哪个线程来清空任务队列，并调用 guest 的 `abix_wasm_on_event_ex` / `on_async` / `on_cancel` 函数。`timeout_ms == 0` 模式表示不设置超时，过期的任务会被标记为失败状态，且不会被传递出去。

在 `shared-memory` 模式下，bridge 负责管理 `create_shared` / `validate_shared` / `shared_data` / `release_shared`。`shared_data` 会从 `Memory::data` 返回一个指针；bridge 不会复制该 shared span。系统会拒绝处理过期 generation、偏移量/长度不匹配的情况以及 `flags != kSharedSpanFlagShared` 状态的请求。在 guest 重新使用或释放该缓冲区之前，必须先释放对应的 generation。

## WAMR 参考实现

`--wasm-runtime wamr` 会额外生成 `bridge/amc_wasm_wamr.cpp`。它仅作为一个参考适配器使用：

```cpp
extern "C" int amc_wasm_register_wamr(amc_wasm::Bridge* bridge);
```

需使用 WAMR 的头文件与库进行构建，调用 `wasm_runtime_full_init()`，加载/实例化该模块，随后在运行 guest 代码之前注册 bridge。AMC 不会对 WAMR 进行链接处理，且在默认构建或 CI 环境中也不会运行 WAMR 示例程序。

## capability 模型

```bash
amc generate fixture.abix -l wasm --wasm-capability world.read -o out/wasm
```

manifest 中记录了 `world.read`；在分发任务之前，宿主必须先调用 `Bridge::add_capability("world.read")`。若缺少必需的 capability，则会返回 `kCapabilityDenied`。针对每个 handle，会通过 `Bridge::use_handle` 来检查 `capability_mask` 的情况。

这些 capability 属于宿主/loader 的策略范畴；它们并非 ABIX 类型，也不属于 `wasm_contract_id` 的组成部分。

## 错误映射

bridge 核心仅会写入 EPCD 值，而不会返回宿主异常或诊断字符串：

```text
status != 0 -> err_ptr = { domain: u64, value: i32, reserved: u32 }, out_len = 0
```

`abix_status` 仅用于 ABIX 的 lease/加载操作。业务错误仍以 EPCD 的形式传递，因此native 代码及 WASM consumer所观察到的 `(domain, value)` 内容是完全一致的。

## 安全性

AMC 不提供沙箱环境。仅有内置的运行时能够强制执行内存、capability 及资源限制。请勿将原生插件描述为处于沙箱环境中，而应说明您所选择的 WebAssembly 运行时。
