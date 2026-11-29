# Artifact 层 C++ ABI 政策

<p align="center">
  <a href="cpp-abi-policy.md">English</a> · 中文
</p>

状态：**自 v0.5 起生效**。本文定义 `-DAMC_ARTIFACT_SHARED=ON` 暴露的二进制契约，以及维持其稳定的评审规则。

## 适用范围

覆盖六个 artifact 层目标：

| 目标               | 安装名                   | CMake 目标      |
| ------------------ | ------------------------ | --------------- |
| `libabix-format`   | `libabix-format.a/.so`   | `AMC::format`   |
| `libabix-abi`      | `libabix-abi.a/.so`      | `AMC::abi`      |
| `libabix-metadata` | `libabix-metadata.a/.so` | `AMC::metadata` |
| `libabix-tools`    | `libabix-tools.a/.so`    | `AMC::tools`    |
| `amc-platform`     | `libamc-platform.a/.so`  | `AMC::platform` |
| `amc-io`           | `libamc-io.a/.so`        | `AMC::io`       |

**不覆盖**稳定线格式（`.abix`、`.semantic`、`.lowering` 和 metadata region）。这些格式有自己的版本策略，见 [abi-metadata_zh.md](abi-metadata_zh.md)；它们只序列化原始记录，绝不写入 C++ 内存布局。

## 两种构建模式，两种契约

### 默认：静态归档

`AMC_ARTIFACT_SHARED=OFF` 是默认值，也是 provider 模块、生成产物和 interop 夹具唯一假设的形态。契约是"头文件 + 归档"：消费者用拿到的头文件重编，并按路径链接归档。没有运行时加载要求、没有 SONAME，也不承诺"分开构建还能兼容"。

该模式下 `SKL_AMC_API` 实际是空操作：ELF 上展开为 `visibility("default")`，未启用 `-fvisibility=hidden` 时不改变任何行为；Windows 上因为未定义 `SKL_AMC_SHARED` 而展开为空。可见性保持编译器默认值。

### 可选：带版本的共享库

`AMC_ARTIFACT_SHARED=ON` 把同样的目标构建成共享库：

- `C_VISIBILITY_PRESET` / `CXX_VISIBILITY_PRESET` = `hidden`；
- `VISIBILITY_INLINES_HIDDEN` = `ON`；
- `VERSION` = `PROJECT_VERSION`（`0.5.0`），`SOVERSION` = `0.5`；
- `SKL_AMC_SHARED` 通过导出目标传播给消费者，`SKL_AMC_EXPORTS` 仅库内可见；
- 库的 `INSTALL_RPATH` 为 `$ORIGIN`，安装后可执行文件为 `$ORIGIN/../lib`。

只有标注了 `SKL_AMC_API` 的声明会被导出。其余符号（包括内嵌的 `ljson` C 库）保持隐藏，因此动态符号表就是**可评审**的 ABI 面。

## 版本号

两个数字同步演进：

| 数字                  | 来源                                          | 含义                                                |
| --------------------- | --------------------------------------------- | --------------------------------------------------- |
| `SKL_AMC_ABI_VERSION` | `include/SKL/AMC/Version.h`                   | C++ ABI 代数，运行时由 `skl_amc_abi_version()` 报告 |
| `SOVERSION`           | `PROJECT_VERSION_MAJOR.PROJECT_VERSION_MINOR` | SONAME 后缀，例如 `libabix-format.so.0.5`           |

1.0 之前，ABI 在**同一个 minor 版本内**稳定：`0.5.0` 与 `0.5.4` 兼容，`0.6.0` 可以不再兼容。这与 `AMCConfigVersion.cmake` 既有的 `SameMinorVersion` 一致。

该数值使用 `SKL/ABIX/Util/Version.h` 的打包规则（`major * 10'000'000 + minor * 100'000 + patch`），并把 patch 位固定为 0：整个 0.5 系列的 `SKL_AMC_ABI_VERSION` 都是 `500000`。有意的 ABI 变更提升 minor，会同时推进 ABI 数值与 `SOVERSION`。

自带一份头文件的消费者可以在启动时校验：

```cpp
#include "SKL/AMC/Version.h"

if (skl::amc::skl_amc_abi_version() != SKL_AMC_ABI_VERSION) {
    // 头文件与共享库来自不同的 ABI 代
}
```

## 无需 bump ABI 的改动

同一 minor 内（patch 版本）允许：

- 修复已有声明的行为，但不改变签名、布局或语义；
- 新增翻译单元，或在保持每个导出符号仍属于同一 SONAME 的前提下移动定义；
- 新增隐藏（不导出）的内部实现；
- 文档改动；不属于稳定机器格式的诊断文本改动。

## 必须 bump ABI 的改动

以下任一情况都需要提升 `SKL_AMC_ABI_VERSION` 与 minor 版本，并更新导出快照：

- 新增、删除或重命名导出符号，包括改变重载集合；
- 改变参数/返回类型、进入名字的默认参数、`noexcept` 或调用约定；
- 改变导出类/结构体的布局（数据成员、基类、虚函数、`alignas`），包括 `skl::amc::Json`、`skl::amc::support::LeaseRegistry`、`skl::amc::MaterializedModule` 暴露的 STL 成员；
- 改变导出枚举的枚举值或底层类型；
- 给已有声明去掉或加上 `SKL_AMC_API`；
- 改变 `SOVERSION` 的推导规则。

## 导出规则

1. 六个目标的公共头文件能触达、且定义在 `.cpp` 中的声明必须带 `SKL_AMC_API`。
2. `inline`、`constexpr`、模板和头文件内联辅助函数不加标注，由消费者本地实例化。
3. 含 out-of-line 成员的类标注类本身，而不是逐个标注成员（`class SKL_AMC_API Json`）。这同时导出该类型的 vtable 与 typeinfo。
4. 第三方 C 代码（`src/ljson`）永不加标注，保持隐藏。
5. 内部层（`amc-util`、`amc-lang`、`amc-pass`、`amc-compilation`、CLI、Tool、Frontend、Backend）是实现库，不属于共享契约。

## 依赖方向

共享构建会把静态归档掩盖的环变成链接错误。artifact 层必须保持以下无环方向：

```text
io ──► format ──► abi ──► metadata ──► tools
        ▲
     platform
```

`format` 不得调用 `abi` 或 `metadata`。这也是 `change_kind_name` 定义放在 format 侧的 `src/SKL/AMC/IR/ChangeKind.cpp`、而枚举声明仍留在 `IR/Verify.h` 的原因：`Diagnostics/Verify.cpp` 需要渲染 change kind，而 diagnostics 位于 ABI 库之下。

## 强制手段

| 门禁                     | 检查内容                                             |
| ------------------------ | ---------------------------------------------------- |
| `amc-version-test`       | 打包往返，以及运行时 version/ABI 访问器              |
| `amc-abi-export-test`    | 动态符号集合与 `tests/abi/exported_symbols.txt` 一致 |
| `amc-boundary-contracts` | 模块依赖方向未变化                                   |
| `ctest`                  | 两种构建模式的全量测试保持通过                       |

`amc-abi-export-test` 仅在存在共享库时运行；静态构建输出 `SKIP`。有意变更 ABI 后重新生成快照：

```sh
python3 tests/abi/export_surface_test.py build/Shared --update
```

## Windows

定义 `SKL_AMC_SHARED` 时 `SKL_AMC_API` 映射为 `__declspec(dllexport)` / `__declspec(dllimport)`，否则为空。安装后的 DLL 与工具同处 `bin/`，不需要 RPATH 等价物。Windows 上的 DLL 构建尚未验证，但上述政策同样适用。
