# Component Model 与 WIT 对齐机制（WAMC-17）

<p align="center">
  <a href="component-model-wit.md">English</a> · 中文
</p>

状态：v0.6.0 版本的评估报告。目前 AMC 尚未采用 WASM Component Model 或 WIT 作为其数据传输格式。

## 范围

本报告对以下内容进行了对比：

- AMC/ABIX WebAssembly profile（`abix.wasmcontract/1`、canonical region、EPCD、handle、事件、共享内存、feature mask）；
- WASM Component Model 以及 WIT canonical ABI。

研究的核心问题是：在无需更改 `wasm_contract_id`、bridge 语义或宿主 API 的前提下，AMC 是否能够将 `.wasmcontract` 投射到 WIT 环境中。

## 当前的 AMC 模型

- 每次调用/事件对应一个 canonical 字节区域；
- 相对于该区域的 `u32` 偏移量及长度信息；
- UTF-8 字符串以及复制/共享的 span；
- 平面 POD、嵌套记录、固定数组以及可选字段；
- 通过 bridge 生成的 opaque `u64` handle；
- 作为输出参数的 EPCD `{domain, value}`；
- 同步 `on_event` 操作，此外还包括额外的异步条目以及任务队列；
- feature mask（`copy-in-out`、`shared-memory`、`async-events`、`nested-records`、`wasm64`）。

## WIT / Component Model

WIT 用于描述带类型的导入与导出操作。Component Model 的 canonical ABI 负责执行降级/升级处理：

- 标量值、`string`、`list<T>`、`record`、`tuple`、`variant`、`enum`、`option`、`result`、`flags`；
- 带有 `own` / `borrow` 接口的资源；
- 用于处理异步操作的 `future` / `stream`；
- 包/world/版本元数据；
- 用于核心模块的适配器组件。

## 对齐矩阵

| AMC 概念           | WIT / Component Model   | 对齐程度                                                                                      |
| ------------------ | ----------------------- | --------------------------------------------------------------------------------------------- |
| 标量 / 枚举        | 标量 / 枚举             | 完全对齐                                                                                      |
| 平面记录           | `record`                | 完全对齐；所有权与编码差异极小                                                                |
| 嵌套记录           | `record` 嵌套结构       | 完全对齐                                                                                      |
| 固定数组 `T[N]`    | `list<T>` 或元组        | 部分对齐；WIT 列表为动态结构                                                                  |
| 可选字段           | `option<T>`             | 语义上完全对齐；AMC 使用标签/保留字节/值字节机制                                              |
| UTF-8 字符串       | `string`                | 部分对齐；WIT 的转换操作依赖指针/长度信息及 realloc 函数，而 AMC 使用预分配区域               |
| span               | `list<T>`               | 部分对齐；AMC 的共享内存、shared span 以及 u32 区域机制在 WIT 中没有直接对应物                |
| handle             | resource `own`/`borrow` | 部分对齐；AMC 通过带 generation 的不可见 `u64` 对象来表示资源，而 WIT 资源则采用自有/借用语义 |
| EPCD 错误          | `result<T, E>`          | 部分对齐；AMC 使用 `i32` 状态码及输出参数机制                                                 |
| 事件               | 导出函数                | 对于单个 `on-event` 对象而言完全对齐；但 payload 的编码方式有所不同                           |
| 异步条目           | `future`/`stream`       | 部分对齐；AMC 的任务队列与超时机制并非 WIT 的原生数据结构                                     |
| 共享内存           | WIT 中无直接对应机制    | 为 AMC 所特有                                                                                 |
| feature mask       | 包/world 版本           | 使用不同的门禁机制；AMC 使用 `wasm_contract_id` 机制                                          |
| `wasm_contract_id` | 组件实例/类型身份       | 两者不可互相转换                                                                              |

## 互操作选项

### 选项 A：保留 AMC ABI 并生成 WIT 适配器

生成一个 WIT world 以及一个用于封装核心模块的轻量级组件适配器：

```wit
package amc:wasm-contract;

world guest {
  import amc:host/call;
  export on-event: func(event-id: u32, payload: list<u8>) -> result<_, u32>;
}
```

该适配器负责管理 canonical region，并将 WIT 类型转换为 AMC 区域的类型。核心 guest 模块及 `wasm_contract_id` 保持不变。这是风险最低的方案，日后也可作为输出扩展功能进行添加。

### 选项 B：用 WIT canonical ABI 替换 AMC ABI

该方案会移除 bridge 中的 canonical region、EPCD 输出参数以及 generation 表，转而使用资源及 `result`。这属于对 guest ABI 的重大重构，而非仅限于测试阶段的修改。此外，除非在 `future`/`stream` 以及宿主扩展上重新构建相关机制，否则现有的共享内存与超时机制也将失效。

### 选项 C：双 profile 方案

同时生成 `abix.wasmcontract/1` 与 WIT 包，通过 AMC contract id 与 WIT world 版本来对 guest 进行标识控制。此方案适用于互操作实验，但会增加需要维护的第二套身份标识及工具链。在 Component Model 工具链得到广泛普及之前，不应将其设为默认方案。

## 决策

针对 v0.6.0 版本：

- 仍以 AMC 的 canonical ABI 作为运行时契约；
- 不使用 WIT 类型来替代 EPCD、handle、shared span 或任务队列；
- 将 WIT 视为**未来的映射层/适配器**，而非数据传输格式；
- 仍保留 `wasm_contract_id` 作为 load gate，WIT 的 world 名称无法替代它；
- 在真正的适配器及合规性测试完成之前，不声明支持 Component Model 功能。

## 后续实验

1. 为 `safe` fixture 生成一个 WIT world，并使用 `wasm-tools component new` 将核心模块进行封装。
2. 测量针对标量、记录及列表调用的适配器开销。
3. 将 EPCD 映射到 `result<T, E>`，并比较边界两侧的错误标识情况。
4. 基于现有的 `u64` handle 表，对资源 `own`/`borrow` 进行原型设计。
5. 结合当前的异步任务队列与超时机制，对 `future`/`stream` 进行评估。

## 非目标要求

- AMC 中不包含任何 Component Model 运行时依赖；
- v0.6.0 版本中不包含由 WIT 生成的本地绑定代码；
- 不对 `.abix`、`400000` 和 `target.pointer_bits = 64` 进行任何修改；
- 不声称 WIT 生成的 world 可以与 `wasm_contract_id` 互换。
