# 平台支持

<p align="center">
  中文 · <a href="platform-support.md">English</a>
</p>

## 支持的平台

AMC 与 ABIX 只支持 **64 位平台**。

| 指针宽度 | 状态               |
| -------- | ------------------ |
| 64 位    | 支持               |
| 32 位    | 不支持；无限期延后 |
| 16 位    | 不支持             |

32 位支持不在当前路线图中，不计划进入 v0.4.x 或 v0.5.0；AMC 也不会把 32 位目标当作“尽力而为”的配置。Rust 前端会在投影任何 ABI 之前，以显式诊断拒绝 32 位 target triple 或 `[target] pointer_bits != 64`。

### layout 支持与 call-ABI 支持是两件事

“支持 64 位”是 **layout/metadata** 层面的结论，不代表所有 64 位调用约定都已建模。当前 call-ABI classifier 只覆盖 x86-64：

| 架构      | layout / metadata / 投影 | call-ABI classifier              | `amc verify` 默认                |
| --------- | ------------------------ | -------------------------------- | -------------------------------- |
| x86-64    | 支持                     | SysV x86-64 与 Win64 x64         | 比较 `CALL_ABI` record           |
| AArch64   | 支持                     | 未实现；不生成 `CALL_ABI` record | `call_abi_unsupported`，非零退出 |
| RISC-V 64 | 支持                     | 未实现；不生成 `CALL_ABI` record | `call_abi_unsupported`，非零退出 |

对非 x86-64 artifact，AMC 仍会记录并校验 layout、类型与投影，但 `recompute_call_abi` 不生成 record。`amc verify` 默认追加 `call_abi_unsupported` 并返回非零，因为缺少 classifier 不能作为 call 兼容的证据；`--allow-unsupported-call-abi` 是显式的纯 layout 校验逃生口。AArch64 AAPCS64/HFA 分类是独立特性，不能从“支持 64 位”推断。

## 为什么 32 位不在范围内

### 64 位 / 128 位身份 hash 是结构性依赖

AMC/ABIX 使用 64 位和 128 位 hash 表示类型身份、布局身份、函数签名、artifact 身份和元数据。这些不是可选的缓存键，而是 `.abix`、`.semantic`、`.lowering` 和生成的 metadata region 所承载的稳定身份模型。

在 32 位平台上：

- 原生 64 位算术需要模拟或辅助例程；
- 把身份截断到 32 位会产生碰撞并破坏稳定身份；
- 为 32 位重新设计身份与 hash 模型会改变 wire format 和所有消费者。

因此 32 位支持不是加一个可移植性开关，而是重新设计核心身份模型。

### ABIX 元数据和查询表对指针/地址空间敏感

ABIX 记录 type、field、function、symbol、interface、error 和 canonical-layout 表；查询路径还维护 module 与 metadata 状态。32 位进程的地址空间小得多，表密集型路径的压力显著更高：

- 指针密集型记录占用地址空间的比例更大；
- 大型模块和多模块查询容易造成 32 位地址空间碎片化或耗尽；
- metadata region 和查询工作集的余量更小，性能和内存压力明显劣于 64 位；
- 64 位 module instance、lease token 和 owner handle 在许多 32 位目标上需要拆成 64 位加载/存储或模拟。

问题不只是速度；地址空间预算会改变 metadata 与查询表的设计。

### owner 与 lease ABI 是 64 位

`abix_owner_handle.module_instance`、`abix_lease`、`abix_module_instance` 都是 `uint64_t`。owner/lease 生命周期假定 64 位身份空间和具有稳定 64 位整数表示的目标 ABI。支持 32 位意味着在现有模型之上再引入按目标变化的 owner/owned-view 布局和 lease 处理。

### 测试与维护成本

支持 32 位至少需要：

- i386 SysV、ARMv7 AAPCS、Windows x86 等 ABI 变体；
- 目标相关的 owner/owned-view 布局与 ABI 检查；
- 跨目标 backend 测试和 CI runner；
- 针对没有当前用户需求的新配置持续调试。

当前需求不足以支撑这部分维护成本。

## “不支持”的含义

- 没有 32 位 CI 或测试矩阵。
- 不保证生成的投影、owner/owned-view 布局、metadata 或查询结果在 32 位上正确。
- 32 位目标应当 fail closed（`pointer_bits != 64`），而不是输出尽力而为的结果。
- 仅与 32 位执行相关的 bug report 不在处理范围内。

## 何时重新考虑

如果要重新考虑 32 位，需要一份覆盖以下内容的设计提案：

1. 64 位/128 位身份与 hash 策略；
2. metadata/query 表布局与地址空间预算；
3. 各目标 ABI 下的 owner/owned-view/lease 布局；
4. target-aware backend 布局与代码生成；
5. 真实的跨目标测试矩阵。

在此之前，32 位将无限期延后，不属于主线路线图。

## call-ABI 建模范围

分类器建模 x86-64 SysV 与 Windows x64 的寄存器/栈形状，但对无法证明原生调用形状的值有意 fail closed：

- bitfield 按实际占用的 bit 分类，而不是按声明的整数类型。跨 eightbyte 边界的 packed bitfield 会把每个被触碰的 eightbyte 标为 `INTEGER`；bitfield 的字节偏移未对齐不会单独把可走寄存器的聚合类型判成 `MEMORY`。
- SysV 栈槽按参数的自然对齐放置（over-aligned record/vector 对齐到该边界；调用点至少 16-byte 对齐）。Win64 仍在 32-byte shadow space 之后使用 8-byte 栈槽。
- 数组元素身份必须显式存在。现代 artifact 通过 `TYPE_ELEMENTS` 携带；缺失时按 unsupported 处理，不再从记录的源拼写猜测。
- 多态 C++ record（含 vptr 或虚基类）不按原生 vtable 建模。按值使用这类 record 属于不支持：函数不会得到猜测的 `CALL_ABI` record。指向多态 record 的指针/引用仍是普通指针，照常建模。
- 异常表、RTTI 和原生 vtable 内容不在 call-ABI digest 内。artifact 可以描述函数的值形状，但不声称其 unwind 或 RTTI 元数据可互换。

## Vector 调用 ABI 范围

call-ABI 分类器只建模 x86-64 的 SSE/AVX 寄存器文件，不覆盖完整的编译器 target-feature 矩阵：

- SysV x86-64 的 128-bit vector 使用一个 XMM 寄存器；
- SysV x86-64 的 256-bit vector 使用一个 YMM 寄存器（AVX2）；
- Win64 的 128/256-bit vector 参数按引用传递，返回值放在 XMM0/YMM0；
- Win64 有四个按位置分配的实参槽：按位置使用 RCX/RDX/R8/R9 或 XMM0-XMM3，而不是两个独立寄存器文件。第五个及之后的槽在栈上；
- 512-bit vector 有意不建模，按 memory 处理，不宣称 AVX-512 兼容。

开发机为 **Intel Core i7-14700K（Raptor Lake）**，支持 AVX2，但**不支持 AVX-512**，因此 AVX-512 不在当前测试矩阵内。分类器不在运行时探测 CPU 特性； 256-bit vector 类型隐含目标支持 AVX2。跨目标测试使用 Zig + Wine 覆盖 Windows x64，使用宿主工具链覆盖 SysV x86-64。

## 相关文档

- [ABIX lease ABI](https://github.com/Sukanle/ABIX/blob/main/docs/abix/lease.md)
- [ABIX STD 布局](https://github.com/Sukanle/ABIX/blob/main/docs/abix/std.md)
