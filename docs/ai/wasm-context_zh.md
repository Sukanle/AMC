# AI 工具的 WASM 上下文

<p align="center">
  <a href="wasm-context.md">English</a> · 中文
</p>

`amc context` 和 `amc context --format json` 均包含一个 `wasm` 部分，该部分由与 `amc generate -l wasm` 相同的 WASM-safe 分类器计算得出。

## LLM 概要

```bash
amc context fixture.abix
```

文档的结尾内容为：

```text
## WASM projection
wasm_contract_id: 0x...:0x...
profile: 100000 contract: 100000 guest_pointer_bits: 32 features: copy-in-out
safe functions:
  - hello_add
  - hello_make_point
safe types:
  - HelloPoint
rejected/unsafe:
  - wasm.unsupported.pointer: ...
```

## JSON

```bash
amc context --format json fixture.abix
```

```json
{
  "wasm": {
    "wasm_contract_id": "0x...:0x...",
    "wasm_profile_version": 100000,
    "wasm_contract_version": 100000,
    "features": ["copy-in-out"],
    "features_mask": 1,
    "guest_pointer_bits": 32,
    "types": ["HelloPoint"],
    "functions": [{ "name": "hello_add", "signature": "0x...:0x..." }],
    "interfaces": [],
    "events": [],
    "rejected": []
  }
}
```

`--no-names` 会将类型/函数名称替换为对应的哈希值；索引与 contract id 保持不变。

## 提示说明

- WASM-safe 子集仅属于一种**投影**，而非 32 位目标架构。请勿建议修改 `target.pointer_bits` 或添加 `wasm32` 目标。
- 应使用 `wasm_contract_id` 作为 load gate，此时宿主 ABI、包名以及无关类型均会被排除。该标识符需涵盖 profile/contract 版本、feature mask、`guest_pointer_bits` 以及 canonical body，因此仅拥有相同版本的 `100000` 是不够的。
- 0.5.x 版本的 AMC 所生成的 sidecar 与 guest 在 feature mask 出现之前就已构建完成。请使用重新构建的 v0.5.2（2026-12-07）或更高版本重新生成它们；绝不可对旧版 sidecar 进行 `features` 的修补，也不得放宽 load gate 的限制。
- 运行时选择由宿主负责。AMC 不会捆绑 WAMR/wasmtime。
- `--wasm-guest` 可选择 `rust`（默认值）、`c`、`assemblyscript`、`typescript` 或 `all`；对应的 TypeScript 辅助工具位于宿主端，而非 JavaScript guest 运行时中。
- `--wasm-feature` 可以添加 `shared-memory`、`async-events`、`nested-records` 和 `wasm64`，它们都会改变 `wasm_contract_id` 的值。若要实现零拷贝，shared span 需要 `Memory::data`；异步事件则通过 bridge 的任务队列以及 `abix_wasm_on_event_ex` / `on_async` / `on_cancel` 这些条目来处理。
- 请勿声称原生插件处于沙箱环境中；唯有内置的运行时才能实现沙箱隔离。
- Python/JS 与 Component Model/WIT 目前只是评估报告，不是受支持的 guest 运行时或 wire format。见 `docs/lang/wasm/python-js-paths_zh.md` 与 `docs/lang/wasm/component-model-wit_zh.md`。
- 业务错误应使用 EPCD `(domain, value)` 身份标识，而非 `abix_status`。
- 字符串/span 类型的返回值在 v0.5.x 版本中尚未支持，应通过参数或 handle 来传递数据。
