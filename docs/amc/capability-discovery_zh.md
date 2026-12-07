# capability 发现

<p align="center">
  <a href="capability-discovery.md">English</a> · 中文
</p>

AMC 会在构建产物以及生成的语言绑定中记录各种能力信息。该发现机制绝不会猜测私有的 C++ 代码细节：仅会暴露那些前端能够验证并记录的实体。

## 源代码已就绪

通过 `[[expose]]` 声明，可要求 C++ 前端为不可见 handle 生成 C 语言的 thunk 函数。前端会记录以下信息：

- 该 handle 的 TypeID 以及对应的 `create` / `destroy` thunk 函数；
- 每个方法 thunk 的函数签名；
- 若存在命名接口 contract，则还会记录 `[[interface]]` / `[[implements]]` 相关信息。

`amc build` 会将这些信息写入以下位置：

- `<artifact>.abix` — ABI 实体、接口 contract 以及错误集；
- `<artifact>.semantic` — 源代码层面定义的 exposed-handle 相关信息；
- `<artifact>.lowering` — 后端所使用的、经过验证的 exposed/interface/ownership contract。

生成的绑定代码会为相同的信息提供类型化的值：

| 目标语言 | 暴露的 handle                                    | 接口 contract                                       |
| -------- | ------------------------------------------------ | --------------------------------------------------- |
| Rust     | 来自 lowering contract 的 `Owned<T>` 方法        | 包含 ID、版本、槽位及签名信息的 `capabilities` 模块 |
| C++      | 仅支持移动操作的 `<Type>Handle`                  | `k<Name>Interface`、`<Name>Traits` 以及代理类       |
| Zig      | 包含 `create` / `deinit` / 方法的 `<Type>Handle` | `CapabilityContract` 和 `CAPABILITIES`              |

## 仅支持已编译的模块

当仅存在共享库时，AMC 能够识别：

- 导出的符号表；
- 内嵌的 ABIX 元数据区域（`amc metadata --from-elf`）；
- 显式注册的能力 manifest/接口。

但它无法获取：

- 内联函数或完全去虚拟化的函数；
- 私有成员或私有方法；
- 从二进制文件中移除的本地符号；
- 未被前端工具记录的任意 C++ 语义信息。

## 失败处理策略

被 lowering 的 sidecar 与 artifact 必须来自同一次构建。如果被 lowering 的实体引用了 artifact 中不存在的 TypeID 或签名，`amc generate` 会输出诊断信息并触发 fail-closed，而不会尝试投射过时的数据：

```text
lowering sidecar references an ABI type missing from the artifact: ...
```

对于暴露的 handle、接口方法、所有权机制以及错误处理契约，同样适用此规则：系统会报告无法验证的能力，而不会进行猜测。
