// Native interface partition `support` of skl.amc.core.
// Written by tools/gen_native_core.py.
module;
#include "SKL/AMC/Macros.h"
namespace skl::mics::ct {}
namespace skl::mics::rt {}
namespace skl::mics::utils {}
#include "MICS.h"
#include "SKL/AMC/Support/OwnerLayoutMacros.h"
#include "SKL/AMC/ErrorMacros.h"
#include "SKL/EPCD/Macros.h"
#include <array>
#include <cstddef>
#include <filesystem>
#include <string_view>
#include <list>
#include <string>
#include <memory>
#include <utility>
#include <vector>
#include "SKL/ABIX/CABI/OwnerLease.h"
#include <cstdint>
#include <mutex>
#include <cctype>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iomanip>
#include <iosfwd>
#include <limits>
#include <map>
#include <new>
#include <optional>
#include <ostream>
#include <ratio>
#include <set>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <variant>

export module skl.amc.core:support;

export import :base;
import skl.mics;
import skl.epcd;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;

export namespace skl::amc::support {

// Top-level commands and aliases. The command-to-spelling table lives in
// `SKL/AMC/CLI/Reflect.h`; every command implementation registers its handler
// next to the implementation, so the dispatcher has no switch or name chain.
enum class Command : unsigned {
    NONE,
    BUILD,
    CONTEXT,
    METADATA,
    ADAPTER,
    QUERY,
    INSPECT,
    VALIDATE,
    PUBLISH,
    FETCH,
    VERIFY,
    TARGET,
    DIFF,
    COMPATIBILITY,
    COVERAGE,
    CACHE,
    GENERATE,
    BACKEND,
    FRONTEND,
    COUNT,
};

using CommandHandler = int (*)(const std::filesystem::path &executable_dir);

inline std::array<CommandHandler, static_cast<size_t>(Command::COUNT)> &command_handlers() {
    static std::array<CommandHandler, static_cast<size_t>(Command::COUNT)> handlers{};
    return handlers;
}

inline bool register_command_handler(Command command, CommandHandler handler) {
    if (command == Command::NONE || command == Command::COUNT) return false;
    command_handlers()[static_cast<size_t>(command)] = handler;
    return true;
}

inline CommandHandler command_handler(Command command) {
    if (command == Command::NONE || command == Command::COUNT) return nullptr;
    return command_handlers()[static_cast<size_t>(command)];
}

}   // namespace skl::amc::support

// Shared MICS-backed enum name/value lookup.
//
// Each module publishes its own `*\/Reflect.h` header with SKL_RFS_ENUM
// registrations; these helpers only walk the registered TypeInfo table.



export namespace skl::amc::reflect {

template<typename E>
const char *enum_name(E value, const char *fallback) {
    for (const auto &entry : SRefl::TypeInfo<E>::list)
        if (entry.value == value) return entry.name.data();
    return fallback;
}

template<typename E>
E enum_value(std::string_view name, E fallback) {
    for (const auto &entry : SRefl::TypeInfo<E>::list) {
        if (entry.name.size() != name.size()) continue;
        bool equal = true;
        for (size_t i = 0; i < name.size(); ++i)
            if (entry.name.data()[i] != name[i]) {
                equal = false;
                break;
            }
        if (equal) return entry.value;
    }
    return fallback;
}

}   // namespace skl::amc::reflect

export namespace skl::amc {

class Json {
public:
    using Array = std::vector<Json>;
    using Member = std::pair<std::string, Json>;
    using Object = std::vector<Member>;

    enum class Type {
        NULL_,
        BOOLEAN,
        NUMBER,
        STRING,
        ARRAY,
        OBJECT,
    };

    Json();
    Json(bool value);
    Json(double value);
    Json(int value);
    Json(long long value);
    Json(unsigned value);
    Json(const char *value);
    Json(std::string value);
    Json(const Json &other);
    Json(Json &&other) noexcept;
    Json &operator=(const Json &other);
    Json &operator=(Json &&other) noexcept;
    ~Json() = default;

    static Json object();
    static Json array();

    Type type() const;
    bool is_null() const;
    bool is_object() const;
    bool is_array() const;

    // Object access.
    Json &set(std::string key, Json value);
    const Json *find(std::string_view key) const;

    // Array access.
    void push_back(Json value);
    const Array &items() const;

    bool as_bool(bool fallback = false) const;
    double as_number(double fallback = 0) const;
    std::string as_string(std::string fallback = {}) const;

    std::string dump() const;
    std::string dump_pretty(unsigned indent = 2) const;

private:
    friend bool parse_json(std::string_view text, Json &value, std::string &error);
    // Owns the C tree. Defined in Json.cpp so this header never names a type
    // from the JSON library.
    struct Owner;

    Json(std::shared_ptr<Owner> owner, void *node);
    static Json from_owned(void *node);
    static Json from_pooled(std::shared_ptr<Owner> owner, void *node);
    static void *clone_node(const Json &value);
    void replace_root(void *node);
    void invalidate_cache() const;
    void populate_cache() const;

    std::shared_ptr<Owner> owner_;
    void *node_ = nullptr;
    mutable Array items_cache_;
    mutable bool cache_valid_ = false;
    // Each find() returns a snapshot copy. They live in a std::list so that a
    // returned pointer stays valid when more find() calls are made on the same
    // object (a std::vector would reallocate and dangle earlier results).
    // std::list, unlike std::deque, supports an incomplete element type, which
    // is required here because Json is still incomplete inside its own
    // definition.
    mutable std::list<Json> find_cache_;
};

bool parse_json(std::string_view text, Json &value, std::string &error);

}   // namespace skl::amc

export namespace skl::amc::support {

// Source/projection languages and provider capabilities. The spellings are
// registered once here; provider constructors, CLI dispatch and the JSONL
// protocol all use these enum values instead of string comparisons.
enum class Language {
    UNKNOWN,
    CPP,
    LUA,
    RUST,
    ZIG,
    WASM,
};

enum class Capability {
    UNKNOWN,
    FRONTEND,
    BACKEND,
};

inline const char *language_name(Language language) { return amc::reflect::enum_name(language, "unknown"); }

inline Language language_from(std::string_view name) {
    return amc::reflect::enum_value<Language>(name, Language::UNKNOWN);
}

inline const char *capability_name(Capability capability) { return amc::reflect::enum_name(capability, "unknown"); }

inline Capability capability_from(std::string_view name) {
    return amc::reflect::enum_value<Capability>(name, Capability::UNKNOWN);
}

}   // namespace skl::amc::support


SKL_RFS_ENUM(skl::amc::support::Capability)
SKL_RFS_ENUM_VALUE(skl::amc::support::Capability::FRONTEND, "frontend")
SKL_RFS_ENUM_VALUE(skl::amc::support::Capability::BACKEND, "backend")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::support::Language)
SKL_RFS_ENUM_VALUE(skl::amc::support::Language::CPP, "cpp")
SKL_RFS_ENUM_VALUE(skl::amc::support::Language::LUA, "lua")
SKL_RFS_ENUM_VALUE(skl::amc::support::Language::RUST, "rust")
SKL_RFS_ENUM_VALUE(skl::amc::support::Language::ZIG, "zig")
SKL_RFS_ENUM_VALUE(skl::amc::support::Language::WASM, "wasm")
SKL_RFS_ENUM()

// Host implementation of the ABIX cross-language lease C ABI.
//
// ABIX defines `abix_lease_api`, `abix_lease_registry` and the status values in
// `SKL/ABIX/CABI/OwnerLease.h`. The Host owns the registry and the module
// table; this class is AMC's public reference Host. It is infrastructure, not
// part of the compiler frontend/backend dependency graph.
//
// Rules implemented here:
//   * the registry is registry-scoped: the same numeric token in two registries
//     is unrelated;
//   * acquire reuses the existing `ModuleControl` lease count;
//   * the Host never calls `try_acquire_lease`/`release_lease` while holding a
//     Host lock. The module table, its lookup/in-flight gate and the idle rule
//     live in ABIX (`SKL/ABIX/Interface/ModuleTable.h`), so a pin/unpin hook may
//     re-enter the Host and ABIX fails a re-entrant acquire closed instead of
//     the Host deadlocking;
//   * `find_module` returns a snapshot that keeps the registration alive;
//     `unregister_module` reports BUSY until every snapshot, in-flight acquire
//     and module lease is gone, so the caller may destroy the `ModuleControl`
//     as soon as `unregister_module` succeeds;
//   * `registry_destroy` enters CLOSING, returns BUSY while leases are live,
//     and rejects new acquires after CLOSING;
//   * release of an unknown or already-released token is a no-op.



export namespace skl::amc::support {

class LeaseRegistry {
public:
    LeaseRegistry() = default;
    ~LeaseRegistry();

    LeaseRegistry(const LeaseRegistry &) = delete;
    LeaseRegistry &operator=(const LeaseRegistry &) = delete;

    // Fill a C ABI function table that points back at this Host. The Host must
    // outlive every registry and every lease created through the table.
    [[nodiscard]] abix_lease_api make_api() noexcept;

    // Host-side module table. `register_module` assigns a fresh
    // `ModuleInstanceId` and activates the control; `unregister_module` begins
    // draining and returns BUSY while any lease is still live.
    abix_status register_module(skl::abix::poly::ModuleControl &control);
    abix_status unregister_module(abix_module_instance module);

    // Synchronous lookup used by the Host and by tests. Returns null when the
    // module is not registered. A non-null snapshot keeps the registration
    // alive: `unregister_module` reports BUSY until every snapshot is dropped,
    // so `*snapshot` is safe for as long as the snapshot is held.
    [[nodiscard]] std::shared_ptr<skl::abix::poly::ModuleControl> find_module(abix_module_instance module) noexcept;

    // C ABI entry points. These are public so a Host can expose them directly
    // without going through `make_api`.
    abix_status create_registry(abix_lease_registry **out_registry);
    abix_status destroy_registry(abix_lease_registry *registry);
    abix_status acquire(abix_lease_registry *registry, abix_module_instance module, abix_lease *out_lease);
    void release(abix_lease_registry *registry, abix_lease lease) noexcept;

    // Opaque per-registry state. Public only so the .cpp can cast the C handle;
    // it is not part of the Host's usable surface.
    struct Registry;

private:
    static abix_status registry_create_entry(void *context, abix_lease_registry **out_registry);
    static abix_status registry_destroy_entry(void *context, abix_lease_registry *registry);
    static abix_status acquire_entry(
        void *context, abix_lease_registry *registry, abix_module_instance module, abix_lease *out_lease);
    static void release_entry(void *context, abix_lease_registry *registry, abix_lease lease) noexcept;

    // Host-side locking, lookup/in-flight gating and the idle rule are ABIX's
    // (`ModuleTable`); this class owns only the registry-scoped token tables.
    skl::abix::poly::ModuleTable _modules;

    std::mutex _registry_mutex;
    std::vector<Registry *> _registries;
};

}   // namespace skl::amc::support

export namespace skl::amc::support {

// Stable helper names for `create = "auto"` / `destroy = "auto"` ownership
// policies. The Rust frontend emits these thunks and the build layer resolves
// the same names when it links the [[owned]] record.
inline std::string auto_owned_name(std::string_view type, std::string_view action) {
    std::string name = "__amc_auto_";
    name += action;
    name += '_';
    for (const char c : type) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_')
            name += c;
        else
            name += '_';
    }
    return name;
}

inline std::string auto_create_name(std::string_view type) { return auto_owned_name(type, "create"); }

inline std::string auto_destroy_name(std::string_view type) { return auto_owned_name(type, "destroy"); }

}   // namespace skl::amc::support

export namespace skl::amc::support {

// Canonical ABIX owner handle layout. The C ABI is authored by
// SKL/ABIX/CABI/OwnerLease.h and its 64-bit layout is published as
// ABIX_OWNER_HANDLE_JSON. CMake reads that metadata and defines the
// AMC_ABIX_OWNER_* macros for targets that compile this header; the defaults
// below keep standalone consumers working. AMC and ABIX support 64-bit
// platforms only, so a 32-bit artifact cannot match this layout and is
// rejected by the owner-handle validation instead of receiving a derived
// 32-bit table.

struct OwnerHandleLayout {
    uint32_t pointer_size = 8;
    uint32_t size = 32;
    uint32_t align = 8;
    uint32_t object = 0;
    uint32_t mode = 8;
    uint32_t flags = 12;
    uint32_t destroy = 16;
    uint32_t module_instance = 24;
};

inline OwnerHandleLayout owner_handle_layout(uint32_t pointer_size) {
    OwnerHandleLayout layout;
    layout.pointer_size = pointer_size;
    layout.size = AMC_ABIX_OWNER_SIZE;
    layout.align = AMC_ABIX_OWNER_ALIGN;
    layout.object = AMC_ABIX_OWNER_OBJECT;
    layout.mode = AMC_ABIX_OWNER_MODE;
    layout.flags = AMC_ABIX_OWNER_FLAGS;
    layout.destroy = AMC_ABIX_OWNER_DESTROY;
    layout.module_instance = AMC_ABIX_OWNER_MODULE_INSTANCE;
    return layout;
}

inline bool is_owner_handle_name(std::string_view name) { return name.rfind("abix_owner_", 0) == 0; }

inline bool is_owned_string_name(std::string_view name) {
    return name.rfind("abix_owned_str", 0) == 0 || name.rfind("abix_owned_text_", 0) == 0;
}

inline bool is_owned_span_name(std::string_view name) { return name.rfind("abix_owned_span_", 0) == 0; }

}   // namespace skl::amc::support

export namespace skl::amc::support {

// OS process id. Used to keep temporary artifact and anchor paths unique when
// a build system launches several `amc` processes for the same project.
uint64_t process_id() noexcept;

// A process-unique, monotonically increasing suffix for temporary paths and
// cache staging names.
std::string unique_process_suffix();

}   // namespace skl::amc::support
