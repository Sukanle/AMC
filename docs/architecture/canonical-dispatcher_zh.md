# 单入口 canonical dispatcher 与 WASM bridge 的分工

<p align="center">
  中文 · <a href="canonical-dispatcher.md">English</a>
</p>

## 结论

AMC **不**把单入口 canonical dispatcher 作为原生代码的默认调用路径。原生侧保持：

1. **静态/编译期消费者**：使用生成的目标语言投影直接调用生成的 `extern "C"` wrapper（编译期检查）。
2. **动态原生宿主**（插件、热重载、带原生 FFI 的脚本宿主）：使用加载期元数据表 + `amc_library_*`（见 `docs/amc/metadata-capi.md`），先按 128-bit 签名 hash + 规范身份查表，再通过 ABIX loader 取得并调用原生符号。

单入口 canonical dispatcher 作为**未来可选模式**保留：当宿主无法或不希望逐符号 `dlsym`、只需要一个稳定 FFI 入口进入原生库时再生成。默认不生成，因为它会引入编码层、错误/所有权协议和第二套调用面，而逐导出 wrapper 不需要这些成本。

托管语言（JS/TS、Python）、沙箱 guest 与跨平台字节码仍由 WASM bridge 承担。两者共享 ABIX 契约类型系统与错误域，但运行时边界不同。

## 对比

| 方式                                      | 入口面                                                                       | 身份 / 校验                                                   | 所有权与错误                                                                           | 隔离                      | 适用场景                                                 |
| ----------------------------------------- | ---------------------------------------------------------------------------- | ------------------------------------------------------------- | -------------------------------------------------------------------------------------- | ------------------------- | -------------------------------------------------------- |
| 逐导出 wrapper + 静态投影                 | 每个导出一个 `extern "C"` 符号                                               | 构建期 `.abix` 一致；编译期 layout 断言                       | 各语言类型化 wrapper；`[[contract]]`/`[[error]]`/`[[adapt]]`                           | 原生进程                  | C++/Rust/Zig 编译期消费者（默认）                        |
| 原生 loader + hash 表（`amc_library_*`）  | 每个导出解析出的符号指针                                                     | 运行期 hash 索引 + 完整规范签名/名称 + region 内容 hash/版本  | 复用原生 wrapper；调用方负责生命周期                                                   | 原生进程                  | 原生插件、热重载、能力发现                               |
| 单入口 canonical dispatcher（可选，拟议） | 每个库一个带版本入口（如 `amc_dispatch`）+ function id + canonical 参数/结果 | dispatcher 表版本 + 签名 hash；`.abix` 闭集合                 | canonical value 编解码、显式 owned/out 缓冲、EPCD 风格错误                             | 原生进程内，无沙箱        | 无法或不希望 `dlsym` 的原生脚本宿主 / FFI 面；ABI 防火墙 |
| WASM bridge（`amc generate -l wasm`）     | guest `on_event`（及 async/cancel 变体）                                     | `wasm_contract_id`、`features`、`guest_pointer_bits` 加载门禁 | canonical 编解码、带 generation 的 handle 表、capability mask、EPCD 错误、可选共享内存 | 每 guest 独立线性内存沙箱 | JS/TS/Python、沙箱插件、跨平台字节码                     |

## 为什么默认不启用 dispatcher

- **类型化 wrapper 已是快速路径。** 单入口 dispatcher 必须对每个参数/结果做 canonical value 编解码，为字符串/span/owned 值增加分配或调用方缓冲管理，并在调用点丢失编译期类型检查。
- **原生插件不需要它。** 元数据表已经把稳定签名 hash 映射到原生符号，`amc_library_lookup_export` 直接返回可调用指针，宿主只需转换一次类型；这保留了直接 C ABI 调用约定和既有 `[[adapt]]`/`[[contract]]` 语义。
- **通用入口是第二套需要版本化的 ABI。** 它的 wire format 必须跨 AMC/ABIX 版本与架构稳定，需要与 WASM bridge 相同的 canonical value 规则，以及每种 ABIX 安全类型的规则；在 canonical value 契约冻结之前匆忙推出会制造一个更弱的 ABI 面。
- **它不提供隔离。** 原生 dispatcher 在宿主进程内运行、拥有完整内存访问；安全性仍需来自 WASM 沙箱或进程隔离，而不是单入口符号本身。

## 后续若启用时的设计草案

最小可用形态是围绕闭导出集合生成的静态 switch，而不是运行时解释器：

```c
/* 每个库生成一份，与其它 C ABI 面一样带版本。 */
amc_status amc_dispatch(
    uint32_t dispatch_version,
    uint32_t function_id,        /* artifact 导出表中的稳定索引 */
    const amc_value *args,
    uint32_t arg_count,
    amc_value *out,
    uint32_t out_capacity,
    amc_error *error);           /* status + domain/value/condition 文本 */
```

约束：

- `function_id` 必须来自 `.abix` 携带的同版本导出表；dispatcher 在调用 wrapper 前按 canonical 签名校验参数个数/种类并拒绝不匹配的调用。
- 只接纳 ABIX-safe 类型；任何需要原生 lowering 的类型在生成期给出明确的 `unsupported` 诊断并 fail-closed，与 WASM safe 子集规则一致。
- 生成的 switch 在解码后调用现有生成的 `extern "C"` wrapper，因此源内标记、 layout 断言、`[[adapt]]`、owned/lease 契约和 `[[error-set]]` 保持不变。
- 错误使用 ABIX EPCD 错误域 + 状态码，与 WASM bridge 一致；owned 结果带显式释放入口或复用现有 lease ABI。
- 入口是 opt-in（例如未来 `--dispatch canonical` / 配置开关），与逐导出 wrapper 叠加存在，绝不替换正常链接路径。
- 元数据表与 dispatcher 共享同一闭导出集合和版本校验，宿主可以查签名 hash、通过 `amc_dispatch` 传 function id，并保持同一错误词汇表。

待冻结的前提：与 WASM bridge 共享的 ABIX canonical value 编码（含字符串/span/ owned 结果）、原生调用方的错误/所有权规则，以及启用默认前的编解码开销基准。

## 与 WASM bridge 的分工

| 关注点         | 原生 loader + wrapper                    | canonical dispatcher（可选）        | WASM bridge                                          |
| -------------- | ---------------------------------------- | ----------------------------------- | ---------------------------------------------------- |
| 接口定义       | `.abix`（ABIX IR）                       | `.abix` + canonical value schema    | `wasmcontract` + `.abix` 投影                        |
| guest/插件编译 | 宿主原生工具链                           | 宿主原生工具链                      | `wasm32` guest 工具链                                |
| 调用方式       | 逐导出原生调用                           | 单个 `amc_dispatch` 调用            | `on_event` + 宿主 `Dispatch`                         |
| 构建期类型安全 | 生成投影 + `static_assert`/comptime 断言 | 运行期按 canonical 签名检查参数形状 | 加载门禁 + bridge 解码检查                           |
| 内存所有权     | 原生所有权/`[[contract]]`/lease ABI      | 显式 canonical 缓冲 / owned 释放    | guest handle + bridge 管理的 canonical region        |
| 隔离/能力      | 无                                       | 无                                  | 线性内存 + capability mask + 可选共享内存            |
| 运行时依赖     | ABIX loader（`dlopen`/`dlsym`）          | 除库本身外无                        | 用户选择的 WASM 引擎（WAMR/…），由 mcpp feature 管理 |

选择建议：

- 编译期 C++/Rust/Zig 源码：逐导出 wrapper + 语言投影。
- 原生插件、热重载、动态发现：元数据表 + `amc_library_*`（已实现，见 `docs/amc/metadata-capi.md`）。
- 只想要单一 FFI 入口并接受 value codec 的原生脚本宿主：等 canonical value schema 冻结后再评估可选 canonical dispatcher。
- JS/TS/Python、沙箱或跨平台插件：继续使用 WASM bridge，不要走原生 `dlopen` 或原生 dispatcher。
