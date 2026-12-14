# Lease 运行时与生成的 guard

<p align="center">
  中文 · <a href="lease-runtime.md">English</a>
</p>

## 状态

| 层                | 位置                                    | 状态       |
| ----------------- | --------------------------------------- | ---------- |
| ABIX lease C ABI  | `SKL/ABIX/CABI/OwnerLease.h`            | ABIX v0.4  |
| Host 运行时       | `SKL/AMC/Support/LeaseRegistry.h`       | AMC v0.4.0 |
| 生成的 C++ guard  | C++ 投影中的 `LeaseGuard<OwnerOf*>`     | AMC v0.4.0 |
| 生成的 Rust guard | `amc_generated.rs` 中的 `LeaseGuard<O>` | AMC v0.4.0 |

## 两层，一个生命周期

lease 路径刻意分成两层：

```text
Host 运行时（AMC）                          Consumer 包装
┌─────────────────────────────┐            ┌──────────────────────────────┐
│ skl::amc::support::         │            │ LeaseGuard<OwnerOf*>         │
│ LeaseRegistry               │            │                              │
│                             │            │ acquire(api, registry, m)    │
│ registry_create/destroy     │abix_lease  │ create() -> owner            │
│ acquire/release             │_api        │ Drop: destroy -> release     │
│ module table / draining     │            │                              │
└─────────────────────────────┘            └──────────────────────────────┘
```

- `LeaseRegistry` 是 Host：拥有 registry、module table、lease 计数和 `abix_lease_api` 函数表。
- `LeaseGuard` 是 consumer 侧策略：持有 owner handle、registry handle 和 lease token，并强制 `acquire -> create -> destroy -> release`。
- Rust 投影中，生成的 owner handle 按 typestate 拆分：`BorrowedOwnerOf*` 是 borrowed，永不 destroy；`OwnerOf*` 证明 ownership，但裸 drop 只会泄漏；`LeaseGuard<OwnerOf*>` 持有 handle，并在释放 lease 前调用 `destroy_handle`。因此 API-07 的悬空 destroy 路径无法通过安全 guard 表达，`LeaseGuard<BorrowedOwnerOf*>` 也无法通过类型检查。

guard 不实现 registry，runtime 也不知道任何生成的 owner 类型。两者共享的唯一契约是 ABIX C ABI。

## Host 运行时

```cpp
#include "SKL/AMC/Support/LeaseRegistry.h"

skl::amc::support::LeaseRegistry host;
abix_lease_api api = host.make_api();

abix_lease_registry *registry = nullptr;
if (host.create_registry(&registry) != ABIX_SUCCESS) return 1;

skl::abix::poly::ModuleControl control;
control.name = "demo";
if (host.register_module(control) != ABIX_SUCCESS) return 2;

// 告诉 provider 哪个 module instance 拥有它创建的 handle。
amc_module_set_instance(control.id);
```

`unregister_module` 会开始 draining；只要还有 live lease，就返回 `ABIX_ERROR_BUSY`。在所有 guard 释放 lease 之前，模块不会卸载。

Host 不会在持有 Host 锁时执行 ABIX 的 pin/unpin hook。由 `dlopen`/`dlclose` 触发的模块初始化器或析构函数因此可以重入 `acquire`、`release` 或 `find_module`；重入的 `acquire` 会以 `ABIX_ERROR_UNLOADING` fail closed，而不是死锁。ABIX 模块表为每个 in-flight acquire 和快照记录 reservation；只要还有 reservation 或模块 lease，`unregister_module` 就返回 `ABIX_ERROR_BUSY`。`find_module` 快照是读取注册信息的安全方式：它持有 reservation，并在释放前保证调用方的 `ModuleControl` 有效。

## 状态机

模块生命周期是四状态机，pin 是独立的子状态。`ModuleControl` 归调用者所有，`ModuleTable` 拥有注册表和在途 reservation。

```text
state:      loading ──activate──▶ active ──begin_unload──▶ draining ──idle──▶ unloaded
pin state:  idle ──pin──▶ pinning ──ok──▶ pinned ──last release──▶ unpinning ──unpin──▶ idle
                                    └──fail──▶ failed
```

| 状态       | 事件                                      | 结果                                                |
| ---------- | ----------------------------------------- | --------------------------------------------------- |
| `loading`  | `try_acquire_lease`                       | 拒绝；不 pin、不增加 lease                          |
| `loading`  | `activate_module`                         | `loading -> active`                                 |
| `loading`  | `begin_unload`                            | 拒绝                                                |
| `active`   | `try_acquire_lease`，`pin_status = idle`  | `0 -> 1`；执行 `pin`，成功后 `pinned`、`leases = 1` |
| `active`   | `try_acquire_lease`，`leases > 0`         | `n -> n+1`；不重复 pin                              |
| `active`   | `try_acquire_lease`，pinning/unpinning    | fail closed；不增加 lease                           |
| `active`   | `try_acquire_lease`，`pin_status=failed`  | fail closed（粘性）                                 |
| `active`   | `release_lease`，`leases > 1`             | `n -> n-1`；不 unpin                                |
| `active`   | `release_lease`，`leases == 1`            | `1 -> 0`；`unpinning`，执行 `unpin`，回到 `idle`    |
| `active`   | `release_lease`，`leases == 0`            | 拒绝（下溢）；计数保持 0                            |
| `active`   | `begin_unload`                            | `active -> draining`                                |
| `active`   | `wait_for_idle`                           | 仅当无 lease 且无 pin/unpin hook 时为 true          |
| `draining` | `try_acquire_lease`                       | 拒绝；已有 lease 仍可释放                           |
| `draining` | `release_lease`                           | 正常释放；最后一次仍会 unpin                        |
| `draining` | `unregister_module`，无 lease/reservation | `ok`；`draining -> unloaded`，表项删除              |
| `draining` | `unregister_module`，有 lease/reservation | `busy`；保持 draining，调用者重试                   |
| `draining` | `begin_unload`                            | 幂等 `ok`                                           |
| `unloaded` | `try_acquire_lease`                       | 拒绝                                                |
| `unloaded` | `begin_unload` / `mark_unloaded`          | 幂等                                                |

`ModuleTable::reserve` 增加一个在途引用。只要 reservation 或 snapshot 还活着，即使 `leases == 0`，unregister 也返回 `busy`，因此 lookup-then-acquire 窗口不会被误判为静默模块。

## 内存序

这些 atomic 刻意不是 `seq_cst`。规则是：

- **mutex 保护的复合转换** 在 `ModuleWaitState::mutex` 内部使用 `relaxed`，互斥锁本身已经提供顺序；
- **发布给无锁读者的 store** 使用 `release`；
- **无锁读者** 使用 `acquire`；
- `state` 转换使用 `acq_rel` compare-exchange，最终 `unloaded` 用 release store。

| atomic       | 操作                                                 | 顺序      | 理由                                        |
| ------------ | ---------------------------------------------------- | --------- | ------------------------------------------- |
| `state`      | `activate_module` / `begin_unload` CAS               | `acq_rel` | 获取旧状态，同时把转换发布给读者。          |
| `state`      | `module_state` load                                  | `acquire` | 与转换 store 配对，读取其发布的状态。       |
| `state`      | `mark_unloaded` store                                | `release` | 在所有卸载副作用之后发布最终状态。          |
| `leases`     | `wait.mutex` 内的 `fetch_add` / store                | `release` | 更新计数并发布给无锁的 idle/count 读者。    |
| `leases`     | `wait.mutex` 内的 load                               | `relaxed` | 复合转换由互斥锁串行化，不需要额外发布。    |
| `leases`     | `module_lease_count` / `wait_state_is_idle` load     | `acquire` | 与 release 计数 store 配对，读取准确计数。  |
| `pin_status` | `pinning` / `pinned` / `unpinning` / `idle` / failed | `release` | 发布 hook 转换以及排在它之前的 lease 计数。 |
| `pin_status` | `wait.mutex` 内的 load                               | `relaxed` | 互斥锁串行化转换，没有无锁读者。            |
| `pin_status` | `module_is_idle` / `wait_state_is_idle` load         | `acquire` | 与 release pin store 配对。                 |

关键的是 `0 <-> 1` 转换：写者先发布 `leases` 再发布 `pin_status`，idle 读者先读 `pin_status`。acquire 读到 `pinned` 或 `idle` 时，也就读到了与之匹配的 lease 计数。若两个变量都用 relaxed store，弱内存序 CPU 可能先让 pin 状态可见，再让计数可见，正好制造状态机要防止的“pin 还在跑但看起来零 lease”问题。

`ModuleTable` 与 `LeaseRegistry` 使用普通 `std::mutex`；它们的跨线程发布来自 mutex 的 unlock/lock，而不是 atomic。

## ABIX C / freestanding profile

AMC 可以用 `ABIX_RUNTIME_PROFILE=c` 构建 ABIX runtime：

```bash
cmake -S . -B build/cprofile -G Ninja \
  -DAMC_ABIX_RUNTIME_PROFILE=c \
  -DAMC_BUILD_TESTS=ON \
  -DAMC_BUILD_BENCHMARKS=OFF
```

AMC 自动拉取 ABIX 时，该选项会转发为 `ABIX_RUNTIME_PROFILE`。如果使用已安装的 ABIX package，则该 package 必须已经用同一 profile 构建。AMC 同时为自己的 target 定义 `SKL_ABIX_PROFILE_C=1`，因为 `ModuleControl` 只保存 runtime wait state 的指针：所有构造或操作该 control 的翻译单元必须对 wait state 布局达成一致。

`packages/tests/python/corpus/freestanding_generated_test.py` 是 consumer 门禁：

- 构建小 artifact 并生成 C++ 投影；
- 用 `-ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics -nostdlib++` 编译生成头文件与 lease/module smoke；
- 链接 C-profile 的 `libabix-runtime-rcu` / `libabix-runtime-pool` 并运行；
- 输出可执行文件的 `size`。

在普通 checkout 中运行：

```bash
python3 tools/run_c_profile.py
```

runtime DSO 仍需要 C++ TLS destructor 支持，因为 RCU reader slot 是 `thread_local`；profile 移除的是公共头文件里的 STL 类型，不是 TLS ABI 要求。 ABIX 自己的 smoke 与 size 报告见 [ABIX runtime profile](https://github.com/Sukanle/ABIX/blob/main/docs/abix/api_zh.md#运行时-profileabix_runtime_profilec)。

## 生成的 C++ guard

```cpp
using Guard = skl::amc::generated::LeaseGuard<skl::amc::generated::OwnerOfWidget>;

auto guard = Guard::acquire(&api, registry, control.id, [] {
    return skl::amc::generated::OwnerOfWidget(widget_make(7));
});
if (!guard) return 3;
```

guard 是 move-only。析构时先调用 owner 的 destroy，再调用 `api.release(host_context, registry, lease)`。

`LeaseGuard::adopt` 接收 Host 已经 acquire 的 lease 和 owner handle。

## 生成的 Rust guard

```rust
let guard = LeaseGuard::<OwnerOfWidget>::acquire(api, registry, module, || {
    OwnerOfWidget::from_raw(widget_make(7))
})
.expect("lease guard");
```

生成的 guard 会：

- 拒绝 null API、不支持的 `abi_version`、过短的 `struct_size` 以及缺失的 `acquire`/`release`；
- 在 `create` 返回 `None` 时释放 lease；
- 在 `Drop` 中先 destroy owner，再 release lease；
- 保持 move-only，不实现 `Clone`。

## 失败与生命周期规则

- `acquire` 必须先于 `create`；不存在 create/acquire 窗口。
- create 失败必须立即 release lease。
- 先 `destroy`，后 `release`。
- registry 仍有 live lease 时，`registry_destroy` 返回 `ABIX_ERROR_BUSY`。
- 模块仍有 live lease 时，`unregister_module` 返回 `ABIX_ERROR_BUSY`。
- 同一个 token 的重复 release 是 no-op。
- `api`、`registry` 和 `host_context` 必须比所有 guard 活得更久。

## 声明与元数据

C++ guard 直接使用 ABIX 的 `CABI/OwnerLease.h`。Rust 投影会生成一份 `#[repr(C)] abix_lease_api` 声明，但其 size、对齐、字段 offset 和状态值在 ABIX 包或 checkout 提供 `ABIX_LEASE_API_JSON` 时来自该元数据；缺失时回退到 ABIX 0.6.0 值。[ABI 元数据与共享声明](abi-metadata_zh.md) 描述了这套单一事实来源模型。

## 测试

- `tests/unit/lease_interleaving_test.cpp`：上面的状态 × 事件表，以及协作式穷举交错器。对真实 `ModuleControl` / `ModuleTable` / `LeaseRegistry` 代码重放 3 线程 × 5 事件模块程序的全部 756,756 种顺序，以及 3 线程 × 4 事件 registry 程序的全部 34,650 种顺序。每一步都检查 lease 计数、idle 谓词、pin/unpin 平衡和 draining/unloading 不变量。
- `tests/unit/lease_host_test.cpp`：真实线程配合阻塞 pin/unpin hook、busy unregister、pin 期间 registry CLOSING、pin 失败扇出和 snapshot reservation。
- `tests/interop/lease/lease_test.py`：Host registry 生命周期、draining、重复 release、并发，以及 C++/Rust/Zig consumer。
- `packages/tests/python/providers/rust/box_adapt_test.py`：对真实 Rust provider 使用生成的 C++ `LeaseGuard` 和 Rust `LeaseGuard`（acquire、create 失败、adopt、 module instance 校验、先 destroy 后 release、无效 API 拒绝）。

ThreadSanitizer 门禁：

```bash
python3 tools/run_tsan_lease.py
```

它使用独立的 `build/Tsan` 与 `-DAMC_TSAN=ON`，只构建 `amc-lease-interleaving-test` 与 `amc-lease-host-tsan-test`，不 instrument Clang/LLVM。CI 的 Linux job 会运行同一脚本。

## 边界

- `Support/LeaseRegistry` 依赖 ABIX `Lease.h` / `CABI/OwnerLease.h`；不依赖 frontend、backend 或 CLI 命令。
- 生成的 guard 只依赖 ABIX C ABI，不依赖 AMC 的 runtime 类型，因此 consumer 可以换用其他 Host 实现。
