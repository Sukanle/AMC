# Python 与 JavaScript guest 路径（WAMC-16）

<p align="center">
  <a href="python-js-paths.md">English</a> · 中文
</p>

状态：针对 v0.6.0 版本的评估报告。本报告**不**意味着官方 Python 或 JavaScript guest 运行时将会推出。

## 范围

AMC 已经生成了一个与运行时无关的宿主 bridge，以及基于 Rust/C/AssemblyScript 的 guest SDK。本报告将评估用户通常要求的另外两种语言实现方案：

- 通过 WASM 运行时实现的 Python（如 Pyodide、MicroPython、RustPython 等）；
- 通过 WASM 运行时实现的 JavaScript（如 QuickJS、Javy 等），或基于原生 Sidecar 的实现。

相关约束条件如下：

- contract 保持为 `abix.wasmcontract/1`，而 load gate 为 `wasm_contract_id`；
- guest 仍需使用相同的 `env.amc_wasm_call` 导入机制及 canonical region；
- AMC 不会打包任何运行时，也不会对其进行沙箱隔离；
- Python/JS 仅能作为 WASM guest，或以宿主侧/Sidecar 的形式集成，绝不能成为新的 ABIX native provider。

## 可选方案

### Python

| 方案         | 模型                   | 优势                                                                 | 缺点                                                                     |
| ------------ | ---------------------- | -------------------------------------------------------------------- | ------------------------------------------------------------------------ |
| Pyodide      | 编译为 WASM 的 CPython | 完整的 CPython 环境、庞大的标准库、wheels/C 扩展，以及熟悉的开发工具 | 下载体积大（数十 MB）、冷启动慢、内存占用高，且需通过 JS 作为 FFI 中间层 |
| MicroPython  | 小型 Python 子集       | 镜像体积小、启动速度快、易于嵌入                                     | 标准库有限、C 模块较少，需要自定义 bridge 模块                           |
| RustPython   | Rust 实现版本          | 无 CPython ABI，更易于嵌入 Rust 宿主环境                             | Python 功能覆盖不完整；在性能与生态系统方面存在差距                      |
| 原生 sidecar | 独立进程               | 完整的 Python 生态系统及原生 wheels                                  | 无 WASM 沙箱，存在生命周期管理、IPC 通信及安全方面的开销                 |

对于需要强大工具链及高 CPU 计算量的脚本，Pyodide 是最佳选择；而对于小型事件处理程序，MicroPython 和 RustPython 更为合适。以上方案均无法直接替代生成的 Rust/C guest SDK。

### JavaScript

| 方案              | 模型                  | 优势                                                       | 缺点                                                      |
| ----------------- | --------------------- | ---------------------------------------------------------- | --------------------------------------------------------- |
| QuickJS           | 小型 C 解释器         | 镜像体积小、支持 ES2020 语法、C API 简单，适合用于模块开发 | 无 Node API，FFI 操作必须以原生函数形式实现               |
| Javy              | 基于 QuickJS 的工具链 | 提供 JS 到 WASM 的转换流程，采用插件化架构                 | 运行时功能范围较窄，且工具链之间存在较强耦合              |
| Node.js/Deno 宿主 | 宿主端的 JavaScript   | 拥有完整的生态系统                                         | 并非 WASM guest 环境；无法在 guest 沙箱内运行             |
| 原生 sidecar      | 独立进程              | 拥有完整的 npm/Node 生态系统                               | 无 WASM 沙箱，存在 IPC 通信、生命周期管理及安全方面的开销 |

QuickJS 是最适合作为嵌入式 JS guest 的选择。现有的 TypeScript `.d.ts` + `amc_wasm.js` 辅助工具属于宿主端实现，这一结论并未因此改变。

## 集成模型

所有候选语言都需要导入相同的三个 bridge 模块：

```text
env.amc_wasm_call(func_id, in_ptr, in_len, out_ptr, out_cap, out_len_ptr, err_ptr) -> i32
env.amc_wasm_release(handle) -> i32
env.amc_wasm_capability(name_ptr, name_len) -> i32
```

运行时会将这些模块暴露给 guest 语言：

- Pyodide：一种小型 JS/Python 封装层，用于将字节复制到 Python 中 `bytes` 并转换 EPCD 错误；
- MicroPython：C 语言模块或原生函数表；
- QuickJS：围绕 host bridge 模块生成的 `JS_NewCFunction` 封装；
- Javy：生成的 host 导入内容。

canonical codec 保持不变。语言 SDK 仅作为便捷层使用，数据传输格式及 contract id 均不会改变。

## 评估矩阵

| 评估标准                | Pyodide        | MicroPython | RustPython | QuickJS  | Javy      | Sidecar          |
| ----------------------- | -------------- | ----------- | ---------- | -------- | --------- | ---------------- |
| guest 沙箱环境          | 是             | 是          | 是         | 是       | 是        | 否               |
| 镜像大小                | 非常大         | 较小        | 中等       | 较小     | 较小      | 不适用           |
| 冷启动时间              | 较长           | 较短        | 中等       | 较短     | 较短      | 进程启动         |
| Python 代码覆盖范围     | 完全覆盖       | 部分覆盖    | 部分覆盖   | 不适用   | 不适用    | 完全覆盖         |
| JavaScript 代码覆盖范围 | 不适用         | 不适用      | 不适用     | ES2020   | ES2020    | 完全的 Node 环境 |
| 原生/C 扩展功能         | wheels 格式    | 有限        | 有限       | C API    | 有限      | 完全支持         |
| Bridge FFI 机制         | JS glue 机制   | C 模块      | Rust FFI   | C API    | host 导入 | RPC 机制         |
| 异步事件循环机制        | 浏览器/JS 循环 | 小型循环    | Rust 异步  | 事件循环 | 事件循环  | host 环境        |
| 工具链成熟度            | 较高           | 中等        | 中等       | 较高     | 中等      | 较高             |
| 适用于小型模块          | 较差           | 良好        | 中等       | 良好     | 良好      | 较差             |
| 推荐的默认选择          | 否             | 可选        | 可选       | 可选     | 可选      | 否               |

## 决定

针对 v0.6.0 版本：

- 不会提供 Python 或 JavaScript 类型的 guest 运行时；
- 仍将以外部运行时形式，或通过宿主端/sidecar 组件的方式集成 Python/JS；
- 保持 `wasm_contract_id`、bridge 导入项以及 EPCD 不变；
- 仅发布此对比信息，而不会明示官方支持这些语言。

如果宿主需要某种运行时，建议根据需求选择：

- 对于小型 JS 事件处理程序及模块脚本，优先选择 **QuickJS**；
- 对于小型 Python 处理程序，优先选择 **MicroPython**；
- **Pyodide** 仅适用于工具开发或离线生成场景，不适用于每个模块的即时热加载路径；
- 当需要完整的 Python/JS 生态系统，且宿主能够接受放弃 WASM 沙箱机制时，可使用 **sidecar** 组件。

## 后续实验

1. 构建一个 QuickJS bridge 适配器，并端到端运行 `safe` 测试用例。
2. 测量小型事件处理程序在 Pyodide 中的冷启动时间及内存占用情况。
3. 在相同的 canonical codec 上对比 MicroPython 与 RustPython 的表现。
4. 记录每种运行时对应的完整 host API；切勿为 Python/JS 添加新的 ABIX 类型系统。
