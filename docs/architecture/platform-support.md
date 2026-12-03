# Platform support

<p align="center">
  <a href="platform-support_zh.md">中文</a> · English
</p>

## Supported platforms

AMC and ABIX target **64-bit platforms only**.

| Pointer width | Status                               |
| ------------- | ------------------------------------ |
| 64-bit        | Supported                            |
| 32-bit        | Not supported; deferred indefinitely |
| 16-bit        | Not supported                        |

32-bit support is not part of the current roadmap. It is not planned for v0.4.x or v0.5.0, and AMC does not treat a 32-bit target as a best-effort configuration. The Rust frontend rejects a 32-bit target triple or `[target] pointer_bits != 64` with an explicit diagnostic before it projects any ABI.

### Layout support vs call-ABI support

"64-bit supported" is a **layout/metadata** statement, not a claim that every 64-bit calling convention is modeled. The call-ABI classifier currently covers x86-64 only:

| Architecture | Layout / metadata / projections | Call-ABI classifier                   | `amc verify` default                   |
| ------------ | ------------------------------- | ------------------------------------- | -------------------------------------- |
| x86-64       | supported                       | SysV x86-64 and Win64 x64             | compares `CALL_ABI` records            |
| AArch64      | supported                       | not implemented; no `CALL_ABI` record | `call_abi_unsupported`, exits non-zero |
| RISC-V 64    | supported                       | not implemented; no `CALL_ABI` record | `call_abi_unsupported`, exits non-zero |

For a non-x86-64 artifact, AMC still records and verifies layout, types and projections, but `recompute_call_abi` emits no records. `amc verify` adds a `call_abi_unsupported` change and exits non-zero by default, because a missing classifier is not evidence of call compatibility. `--allow-unsupported-call-abi` is the explicit layout-only opt-out. AArch64 AAPCS64/HFA classification is a separate feature; do not infer it from "64-bit supported".

## Why 32-bit is out of scope

### 64-bit and 128-bit identity hashes are structural

AMC/ABIX use 64-bit and 128-bit hashes for type identity, layout identity, function signatures, artifact identity, and metadata. These are not optional cache keys: they are the stable identity model carried by `.abix`, `.semantic`, `.lowering`, and the generated metadata region.

On a 32-bit platform:

- native 64-bit arithmetic is emulated or requires helper routines;
- truncating identities to 32 bits would create collisions and break stable identity;
- redesigning the identity and hash model for 32-bit would change the wire formats and every consumer.

This makes 32-bit support a redesign of the core identity model, not a portability flag.

### ABIX metadata and query tables are pointer-rich

ABIX records type, field, function, symbol, interface, error, and canonical-layout tables. The query path also keeps module and metadata state. A 32-bit process has a much smaller address space, and the table-heavy path has significantly higher pressure:

- pointer-rich records consume a larger fraction of the address space;
- large modules and multi-module queries can fragment or exhaust the 32-bit address space;
- the metadata region and query working set have less headroom, so performance and memory pressure are materially worse than on 64-bit;
- 64-bit module instances, lease tokens, and owner handles require 64-bit loads/stores and emulation on many 32-bit targets.

The problem is not only speed; the address-space budget changes the design of the metadata and query tables.

### The owner and lease ABI is 64-bit

`abix_owner_handle.module_instance`, `abix_lease`, and `abix_module_instance` are `uint64_t`. The owner/lease lifecycle assumes a 64-bit identity space and a target ABI with a stable 64-bit integer representation. Supporting 32-bit would require per-target owner/owned-view layouts and lease handling on top of the existing model.

### Test and maintenance cost

Supporting 32-bit means at least:

- i386 SysV, ARMv7 AAPCS, and Windows x86 ABI variants;
- target-specific owner/owned-view layouts and ABI checks;
- cross-target backend tests and CI runners;
- ongoing debugging for a configuration with no current user demand.

The maintenance cost is not justified by current demand.

## What "not supported" means

- No 32-bit CI or test matrix.
- No guarantee that generated projections, owner/owned-view layouts, metadata, or query results are correct on 32-bit.
- A 32-bit target is expected to fail closed (`pointer_bits != 64`) rather than produce best-effort output.
- Bug reports specific to 32-bit execution are out of scope.

## Revisiting 32-bit

If 32-bit is revisited, it needs a design proposal covering:

1. the 64-bit/128-bit identity and hash strategy;
2. metadata/query table layout and address-space budget;
3. owner/owned-view/lease ABI layout per target ABI;
4. target-aware backend layout and code generation;
5. a real cross-target test matrix.

Until then, 32-bit remains indefinitely deferred and is not part of the mainline roadmap.

## Call-ABI modeling scope

The classifier models the register/stack shape of x86-64 SysV and Windows x64 calls, but it deliberately fails closed for values whose native call shape it cannot prove:

- Bitfields are classified by the bits they actually occupy, not by their declared integer type. Packed bitfields that cross an eightbyte boundary mark every touched eightbyte as `INTEGER`; a bitfield does not make an otherwise register-passable aggregate `MEMORY` just because its byte offset is unaligned.
- SysV stack slots follow the argument's natural alignment (over-aligned records/vectors are aligned to that boundary; the call site is at least 16-byte aligned). Win64 still uses 8-byte stack slots after the 32-byte shadow space.
- Array element identity must be explicit. A modern artifact carries it in `TYPE_ELEMENTS`; an array without it is unsupported rather than guessed from the recorded source spelling.
- A polymorphic C++ record (one with a vptr, or with virtual bases) is not laid out as a native vtable. By-value use of such a record is unsupported: the function gets no `CALL_ABI` record instead of a guessed digest. Pointers and references to polymorphic records are ordinary pointers and remain modeled.
- Exception tables, RTTI and native vtable contents are outside the call-ABI digest. An artifact can describe the value shape of a function without claiming that its unwinding or RTTI metadata is interchangeable.

## Vector call ABI scope

The call-ABI classifier models the x86-64 SSE/AVX register files, not the full compiler target-feature matrix:

- 128-bit vectors use one XMM register on SysV x86-64;
- 256-bit vectors use one YMM register on SysV x86-64 (AVX2);
- Win64 passes 128/256-bit vector values by reference but returns them in XMM0/YMM0;
- Win64 has four positional argument slots: RCX/RDX/R8/R9 or XMM0-XMM3 by position, not two independent register files. The fifth and later slots are on the stack;
- 512-bit vectors are intentionally not modeled. They fail closed to memory and no AVX-512 compatibility claim is made.

The development host is an **Intel Core i7-14700K (Raptor Lake)**. It supports AVX2 but **not AVX-512**, so AVX-512 is out of scope for the current test matrix. The classifier does not probe CPU features at run time; a 256-bit vector type is assumed to imply an AVX2-capable target. Cross-target tests use Zig and Wine for Windows x64 and the host toolchain for SysV x86-64.

## Related

- [ABIX lease ABI](https://github.com/Sukanle/ABIX/blob/main/docs/abix/lease.md)
- [ABIX STD layout](https://github.com/Sukanle/ABIX/blob/main/docs/abix/std.md)
