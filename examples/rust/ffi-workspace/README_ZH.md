# Rust FFI 工作区示例

<p align="center">
  <a href="README.md">English</a> · 中文
</p>

一个端到端使用 AMC 的真实 Cargo 工作区示例：

```text
provider/   Rust cdylib; AMC parses its ordinary functions
consumer/   Rust binary; includes the generated bindings
```

provider 在普通的 Rust 代码中声明 `Box<Widget>` 所有权。AMC 会生成 `extern "C"` thunk 函数、owned-handle contract 以及对应的 Rust 投影代码。而 consumer 仅需要使用 `skl::abix::safe`，因此可以借助 `#![deny(unsafe_code)]` 进行编译。

## 运行

```bash
python3 run.py
```

该脚本的执行流程如下：

1. 运行 `amc build` 以生成 `provider/src/generated/widget_thunks.rs`；
2. 使用 Cargo 构建提供者 cdylib；
3. 在 `consumer/src/generated` 中运行 `amc generate -l rust`；
4. 构建并运行消费者程序。

当 AMC 未位于 `PATH` 时，需设置 `AMC=/path/to/amc`。默认的 Rust 生成版本已内置 ABIX 元数据读取器，因此该工作区无需依赖 AMC 的特定版本，可被复制到其他位置。生成的文件以及 `target/` 会被忽略。

## Cargo `links` / `DEP_*`

provider 包会声明一个 `links = "amc_demo_provider"` 键以及一个较小的 `provider/build.rs`。consumer 依赖该 provider 包，并在自己的构建脚本中读取 `DEP_AMC_DEMO_PROVIDER_LIB_DIR` / `DEP_AMC_DEMO_PROVIDER_LIB_NAME`，因此本地库的位置与名称源自 Cargo 元数据，而无需在 consumer 代码中硬编码。
