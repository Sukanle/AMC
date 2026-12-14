# L3 适配示例

<p align="center">
  <a href="l3-adaptation.md">English</a> · 中文
</p>

L3 是一个显式的适配层：生产者/库拥有那些无法通过普通的 C ABI 推断出的语义。AMC 会将这些规则记录为 contract，而生成的绑定则无需猜测即可直接暴露这些语义。

## 模式

| L3 相关问题            | Contract                                   |
| ---------------------- | ------------------------------------------ |
| 所有者 handle          | `[[owned]]` + `[[contract]]`               |
| 借用后的返回值处理     | `[[contract]]` 结合 `returns = "borrowed"` |
| 回调函数               | ABIX-STD 回调类型或显式的函数指针 Contract |
| 命名错误处理           | `[[error-set]]` + `[[error]]`              |
| 以 handle 为形式的接口 | `[[interface]]` + `[[implements]]`         |
| 原生 STL 参数          | `[[adapt]]`                                |

## 示例：M7 fixture

`tests/interop/m7/` 是一个自包含的 L3 示例，包含一个本地库以及一个 `.abix` contract：

- `l3_session_create` / `l3_session_destroy` 会被记录为 `[[owned]]`；
- `l3_session_div` 拥有命名的 `M7Errors` 错误集以及类型化的 `Result`；
- `l3_session_subscribe` 会传递由调用方拥有的回调函数；
- `L3SessionOps` 会将 `l3_session_get` / `l3_session_set` 绑定为类似 handle 的接口；
- C++、Rust 和 Zig 等语言的调用方均使用相同的本地库以及相同的 `m7.abix`。

可直接运行该示例：

```bash
python3 tests/interop/m7/m7_test.py build/Release/bin .
```

该脚本还涵盖了各种异常情况：

- 目标不匹配的情况会被 `amc target` 拒绝；
- 过期的 `.lowering` sidecar 会被 `amc generate` 拒绝；
- 具有不同布局的本地头文件会在编译时被生成的 ABI 检查所拒绝；
- 接口版本不匹配的情况会在绑定时被拒绝；
- 不同构建产物之间的接口版本差异会由 `amc verify` 报告；
- 生成的代理对象在释放或销毁时会释放其持有的 `InterfaceLease`。

## 示例：实际项目（cmdly）

`tests/interop/cmdly/` 为仅支持 C++ 的 cmdly 行编辑器封装了一层轻量级的 C ABI 接口，随后声明了以下内容：

- 一个属于自身的终端 handle；
- 一个借用的输出字符串；
- 一个带有调用方自有上下文的跨语言按键回调函数。

Rust 侧的 consumer 永远无法看到 cmdly 的 C++ 类、`std::shared_ptr`、模板或 STL 结构；它只能看到已记录的 contract。

## 设计规则

L3 绝不意味着“根据类型名称推断适配器”。其实际含义为：

1. 用户声明该 contract；
2. AMC 会验证该 contract 是否能够以安全的方式被表示；
3. 后端要么生成带类型的封装对象，要么拒绝进行生成。

如果某种类型无法被证明是安全的，`amc build` / `amc generate` 必须输出诊断信息并触发 fail-closed，而绝不能默默地将其 lowering 为原始字节流。
