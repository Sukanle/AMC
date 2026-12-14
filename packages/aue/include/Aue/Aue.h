/*
 * Copyright 2026 Sukanle(https://github.com/Sukanle)
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */
#ifndef AUE_H
#define AUE_H

// Aue: Lua syntax + an ABIX boundary layer (plan direction 4).
//
// L0 Default and L1 Meta share one native module contract. L0 registers the
// module's C functions directly as Lua closures (the golden reference); L1
// registers an empty module table whose `__index` metamethod resolves each
// function through the ABIX contract at call time. The two layers differ only
// in dispatch, so their observable behaviour must be byte-identical — that is
// the semantic guarantee `abix-conformance` enforces.

extern "C" {
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
}

#include <stddef.h>
#include <stdint.h>

namespace skl::aue {

// A Lua-callable native function: returns the number of results pushed.
using Function = int (*)(lua_State *state);

struct Entry {
    const char *name;    // module-qualified lookup key, e.g. "add"
    uint32_t arity;      // declared parameter count (validated by L1)
    Function function;   // native implementation
};

// ABI scalar kinds that Aue can read/write directly through a descriptor. The
// set is deliberately small: unsupported fields stay inaccessible rather than
// silently guessing a layout.
enum class FieldKind : uint32_t {
    INTEGER_SIGNED,
    INTEGER_UNSIGNED,
    FLOATING,
    BOOLEAN,
    POINTER,
    RECORD,
    ARRAY,
    OPAQUE,
    UNKNOWN,
};

// One field of a record type, expressed as an offset into the native object.
// `size` is the ABI width; `kind` decides how the Lua value is encoded.
struct Field {
    const char *name;
    uint32_t offset;
    uint32_t size;
    FieldKind kind;
    // Record/array element type index into Contract::types (0xFFFFFFFF = none).
    uint32_t type_index = 0XFFFFFFFFU;
    // Array length and element stride (0 for non-arrays).
    uint32_t count = 0;
    uint32_t stride = 0;
    // Array scalar element descriptor (used when type_index is not set).
    FieldKind element_kind = FieldKind::UNKNOWN;
    uint32_t element_size = 0;
};

// A record type whose fields can be projected directly into Lua. Nested
// records and array elements refer to this table by index.
struct Type {
    const char *name;
    uint32_t size;
    uint32_t align;
    const Field *fields;
    size_t field_count;
};

// Optional native destructor used by the `__gc` hook. A type without one keeps
// the default no-op hook; a resource-owning type registers its own.
using Destroy = void (*)(void *object);

// The ABIX contract the boundary layer dispatches through. `abi_hash` is the
// `.abix` artifact hash both ends must agree on. `types` is optional; when
// present, `register_contract_types` installs field-access metatables.
struct Contract {
    const char *module;
    const char *abi_hash;
    const Entry *entries;
    size_t entry_count;
    const Type *types = nullptr;
    size_t type_count = 0;
};

// Aue boundary levels. L2 (VM inline dispatch) is not implemented yet; the
// plan's design principle is that the level is chosen at compile time and the
// runtime may only *downgrade*, never upgrade.
enum class Level : uint32_t {
    L0 = 0,   // Default: direct C binding (golden reference)
    L1 = 1,   // Meta: __index contract dispatch
    L2 = 2,   // Native: VM inline dispatch (reserved)
};

// Highest level compiled into this build. L2 is an opt-in native-dispatch
// prototype; it does not patch the Lua VM. When enabled it replaces L1's Lua
// table index with a C-side hash index built at registration.
#if defined(AUE_ENABLE_L2)
constexpr Level compiled_level = Level::l2;
#elif defined(AUE_ENABLE_L1)
constexpr Level compiled_level = Level::L1;
#else
constexpr Level compiled_level = Level::l0;
#endif

// Clamps a requested level to what this build supports (downgrade only).
constexpr Level select_level(Level requested) noexcept {
    return static_cast<uint32_t>(requested) <= static_cast<uint32_t>(compiled_level) ? requested : compiled_level;
}

const char *level_name(Level level) noexcept;

// Run one Lua script under L0 and under `requested`, requiring byte-identical
// observable behaviour. Returns 0 when they agree, 1 when they differ or a
// layer fails; shared by `abix-conformance` and the mtest wrapper.
int run_conformance(const char *script, Level requested);

// L0 Default: eagerly copy every function into the module table.
void register_direct(lua_State *state, const Contract &contract);

// L1 Meta: expose a lazy table; `__index` looks a function up in the contract
// and memoizes it on first access.
void register_meta(lua_State *state, const Contract &contract);

// L2 Native (opt-in prototype): expose a lazy table whose `__index` uses a
// C-side open-addressed hash index built at registration. It does not memoize,
// so every access goes through native dispatch; see Aue/README.md for the
// research scope (this is not a Lua VM patch).
void register_native(lua_State *state, const Contract &contract);

// Registers the module at `requested`, clamped to `compiled_level`. Returns the
// level actually used, so callers can report the (possibly degraded) choice.
Level register_layer(lua_State *state, const Contract &contract, Level requested);

// Installs field-access metatables for every record type in `contract`. The
// metatable name is `<module>.<type>`; unknown fields resolve to nil.
void register_contract_types(lua_State *state, const Contract &contract);

// Overrides the `__gc` hook for one type with a native destructor. The name is
// the full metatable name (`<module>.<type>`), matching register_contract_types.
void register_type_destroy(lua_State *state, const char *type_name, Destroy destroy);

// --- the demo native module (`counter`) ----------------------------------
void register_counter_types(lua_State *state);
const Contract &counter_contract();

}   // namespace skl::aue

#endif
