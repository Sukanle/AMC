# WASM 投影示例

<p align="center">
  <a href="README.md">English</a> · 中文
</p>

构建 fixture，生成 contract/guest/bridge，并检查生成的产物。AMC 本身不包含运行时，需由宿主嵌入相应的运行时。

```bash
cd examples/wasm/hello

amc build -c hello.abic.toml -B .
amc generate hello_wasm.abix -l wasm -o out

# contract sidecar: out/hello_wasm.wasmcontract.json
# guest:             out/guest/rust/amc_wasm.rs, Cargo.toml
# when selected:     out/guest/c/amc_wasm.h/.c
#                    out/guest/assemblyscript/amc_wasm.ts, asconfig.json, package.json
#                    out/guest/typescript/amc_wasm.d.ts, amc_wasm.js, package.json
# bridge:            out/bridge/amc_wasm_bridge.h/.cpp,
#                    out/bridge/amc_wasm_runtime.h/.md,
#                    out/bridge/amc_wasm_manifest.json

rustup target add wasm32-unknown-unknown
cargo build --manifest-path out/guest/rust/Cargo.toml --target wasm32-unknown-unknown
```

使用 `--wasm-guest` 仅生成一个或全部的 guest SDK：

```bash
amc generate hello_wasm.abix -l wasm --wasm-guest c -o out-c
amc generate hello_wasm.abix -l wasm --wasm-guest assemblyscript -o out-as
amc generate hello_wasm.abix -l wasm --wasm-guest typescript -o out-ts
amc generate hello_wasm.abix -l wasm --wasm-guest all -o out-all
```

可选的运行时功能：

```bash
amc generate hello_wasm.abix -l wasm --wasm-feature shared-memory -o out-shared
amc generate hello_wasm.abix -l wasm --wasm-feature async-events -o out-async
amc generate hello_wasm.abix -l wasm --wasm-feature nested-records -o out-records
amc generate hello_wasm.abix -l wasm --wasm-feature wasm64 -o out-wasm64
# all keep the base copy-in-out feature
```

有关 C、AssemblyScript 与 TypeScript helper 的契约，以及异步事件和共享内存相关内容，请参阅 [`docs/lang/wasm/README_ZH.md`](../../docs/lang/wasm/README_ZH.md#guest-sdk)。

宿主需实现 `RuntimeAdapter`（详见 [`docs/lang/wasm/runtime-adapter_zh.md`](../../docs/lang/wasm/runtime-adapter_zh.md)），并嵌入 WAMR、wasmtime、wasm3 或其自研的运行时。WAMR 的参考演示为可选内容：

```bash
amc generate hello_wasm.abix -l wasm --wasm-runtime wamr -o out-wamr
# out-wamr/bridge/amc_wasm_wamr.cpp
```

相同的 contract 也可在 CI 环境中进行门禁控制：

```bash
amc verify --wasm-contract out/hello_wasm.wasmcontract.json other/hello_wasm.wasmcontract.json
amc diff out/hello_wasm.wasmcontract.json other/hello_wasm.wasmcontract.json
```

`hello_add(2, 3)` 是 canonical `i32` 调用；`hello_make_point` 会返回 packed `HelloPoint` 记录（按 `x`、`y` 顺序）。在此过程中，没有宿主指针、`sizeof` 或 `offsetof` 会跨越边界。
