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
#pragma once

#include "SKL/AMC/Lang/Target.h"
#include "SKL/AMC/Support/Language.h"
#include "SKL/AMC/Version.h"

#include <atomic>
#include <stdint.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Language-provider infrastructure shared by every `amc-<language>` executable.
//
// A provider is the language-agnostic description of an AMC language tool: a
// name (e.g. "cpp") plus the capabilities it implements (e.g. "frontend",
// "backend"). The one-shot command line, the `.abic.toml` import config and the
// JSONL IPC handshake are identical for all languages, so they live here; the
// individual capability implementations stay in `AMC/src/Lang/<language>/`.
namespace skl::amc::lang {

// Configuration parsed from the single `[[import]]` section of a `.abic.toml`.
struct OwnedDecl {
    std::string type;        // value type name
    std::string create;      // factory function name (optional)
    std::string destroy;     // release function name (required for `owned`)
    std::string semantics;   // "owned" (default) | "borrow" | "copy"
};

// Per-interaction ownership contract for one function: the mode of its return
// value and of each positional parameter, plus the release entry point for an
// `owned` return.
struct ContractDecl {
    std::string function;
    std::string returns;               // mode string, empty = unspecified
    std::string release;               // release function name (owned returns)
    std::vector<std::string> params;   // positional modes
};

// Error boundary for one function: the status value that means success and,
// optionally, which parameter carries the result value.
//
// v2 requires the error `domain`; a declaration without one is a v1 contract
// and is rejected (AMC does not read the old error schema).
struct ErrorDecl {
    std::string function;
    std::string status;   // "return" (default) | "parameter"
    int64_t success = 0;
    int64_t value = -1;    // local parameter index, or -1 when the return value is the value
    uint64_t domain = 0;   // v2 error identity domain (required)
};

// A request to instantiate a language generic into a concrete type. The
// frontend owns instantiation and constraint checking; AMC only coordinates and
// records the concrete ABI facts. `as` is the exported name of the concrete
// entity (also emitted as a source alias in the instantiation anchor).
struct InstantiateDecl {
    std::string template_name;       // e.g. "abix_span"
    std::vector<std::string> args;   // canonical type arguments, e.g. {"int32_t"}
    std::string as;                  // exported concrete name, e.g. "abix_span_i32"
};

// A request to expose a concrete type as a set of callable capabilities. The
// frontend generates the C thunks (`abix_<Type>_<method>`) and records them as
// ABI entities, so neither the producer nor the consumer writes an adapter.
// Only public members are supported; the type is projected to consumers as an
// opaque handle (`opaque`).
struct ExposeDecl {
    std::string type;                       // concrete type name, e.g. "Counter"
    std::vector<std::string> methods;       // member function names to expose
    std::vector<std::string> constructor;   // constructor parameter spellings (empty = default ctor)
    bool has_constructor = false;           // a `constructor` key was present
    bool destructor = true;                 // expose a destroy entry
    bool opaque = true;                     // consumers see an opaque handle
};

// A declared native↔ABIX-STD parameter adaptation. An STL type must not cross
// the boundary raw (ABI-SPEC §18 requires an explicit mapping), so a native
// parameter type is declared against an ABIX-STD boundary type; the language
// frontend knows how to marshal that native kind onto the boundary, and
// `[[expose]]` then adapts any method that takes it instead of refusing it.
// Only parameters are adapted: a return value mapped to a borrowed view would
// dangle, so returns still require their own contract.
struct AdaptDecl {
    std::string native;    // canonical native kind: std::string | std::string_view | std::vector | std::span
    std::string target;    // ABIX-STD boundary type, e.g. abix_str8 / abix_span_i32
    std::string element;   // element spelling, required for std::vector / std::span
    // Optional ABIX-STD encoding. It is desugared into a typed view target
    // (`abix_text_<enc>`) at configuration time; it is never carried as a
    // per-parameter annotation.
    std::string encoding;
};

// An explicit Rust export. The source function does not have to be
// `extern "C"`: AMC records `as` in the ABI and emits a small
// `#[no_mangle] pub extern "C"` wrapper in the configured thunk source. This
// keeps the handoff explicit instead of guessing which Rust functions cross
// the boundary. `as` defaults to the source function name.
struct RustExposeDecl {
    std::string function;   // Rust source function name
    std::string as;         // exported C symbol; empty = function
};

// An explicit Zig ABI function. The Zig source frontend only parses the
// provable FFI subset; a function produced by `comptime`/`@export` (or one
// declared in an `@import`ed module) cannot be read from the listed files.
// `[[zig.expose]]` lets the user state its concrete C signature instead of
// guessing it. The source function name is what `[[import]].symbols` selects;
// `symbol` overrides the emitted native symbol.
struct ZigExposeDecl {
    std::string function;              // ABI function name
    std::string symbol;                // native symbol; empty = function
    std::string returns;               // ABI return spelling; empty = void
    std::vector<std::string> params;   // ABI parameter spellings
};

// An explicit acknowledgement of a construct the frontend cannot represent in
// the ABI model. The default is fail-closed: an unsupported construct in the
// declared surface stops the build. `declaration` is a qualified record name;
// it also covers every member reported under it (`S` covers `S::(anonymous)`).
struct IgnoreDecl {
    std::string declaration;
    std::string reason;   // optional, documentation only
};

// Runtime boundary validation policy. The mode is recorded in the artifact so
// `amc generate` projects the same policy that `amc build` used.
//   none     - no generated boundary checks
//   boundary - every cross-boundary call validates (default)
//   debug    - checks are compiled only when NDEBUG is not defined
enum class ValidationMode : uint32_t {
    NONE = 0,
    BOUNDARY = 1,
    DEBUG = 2,
};

const char *validation_mode_name(ValidationMode mode);
bool parse_validation_mode(std::string_view value, ValidationMode &mode);

struct Config {
    std::string language;
    std::string db;              // compile_commands.json (optional)
    std::string output;          // [[export]] output, if any
    std::string thunks_output;   // [thunks] output: generated C thunk source
    std::vector<std::string> flags;
    std::vector<std::string> files;
    std::vector<std::string> symbols;
    // [[import]].triple plus the optional [target] assertions. This is the
    // single target source; concrete arch/os/pointer/endianness facts are
    // derived from it by resolve_target_spec().
    TargetSpec target;
    // Global runtime boundary validation. Defaults to `boundary`: an untrusted
    // producer can lie in a wire field, so silent trust is not the default.
    ValidationMode validation = ValidationMode::BOUNDARY;
    std::vector<OwnedDecl> owned;                  // [[owned]] release-policy declarations
    std::vector<ContractDecl> contracts;           // [[contract]] ownership contracts
    std::vector<ErrorDecl> errors;                 // [[error]] error-boundary contracts
    std::vector<InstantiateDecl> instantiations;   // [[instantiate]] generic instantiations
    std::vector<AdaptDecl> adaptations;            // [[adapt]] native↔ABIX-STD parameter mappings
    std::vector<ExposeDecl> exposed;               // [[expose]] automatic capability generation
    std::vector<RustExposeDecl> rust_exposed;      // [[rust.expose]] explicit Rust export handoff
    std::vector<ZigExposeDecl> zig_exposed;        // [[zig.expose]] explicit Zig ABI function
    std::vector<IgnoreDecl> ignored;               // [[ignore]] explicit unsupported-construct acknowledgements
    std::string rust_helper;                       // [rust] helper: amc-rustc-helper path (optional)
    std::vector<std::string> rust_features;        // [rust] features: additive Cargo features
    std::string rust_manifest;                     // [rust] manifest: explicit Cargo.toml (optional)
    std::string rust_edition;                      // [rust] edition: 2015 | 2018 | 2021 | 2024 (optional)
};

// A capability returns this value when it observed a cooperative cancellation
// request. It is not an ordinary failure: the IPC layer reports CANCELLED.
constexpr int kCapabilityCancelled = 130;

// Cooperative cancellation for one provider capability. The token is owned by
// the IPC session and is valid for the duration of the capability call.
class CancellationToken {
public:
    void request() noexcept { _requested.store(true, std::memory_order_relaxed); }
    bool requested() const noexcept { return _requested.load(std::memory_order_relaxed); }

private:
    std::atomic<bool> _requested{false};
};

// The token for the capability currently running on this provider process, or
// nullptr when no capability is active. Capability implementations can poll
// `cancellation_requested()` at safe points.
CancellationToken *current_cancellation() noexcept;
bool cancellation_requested() noexcept;

// A capability the provider exposes. The spelling ("frontend"/"backend") is
// registered in `Support/Language.h`.
struct Capability {
    support::Capability kind;
    int (*run)(const char *input, const char *output);
};

// Language-agnostic description of an `amc-<language>` executable.
struct Provider {
    Provider(std::string language_, std::vector<Capability> capabilities_,
        std::string version_ = SKL_AMC_VERSION_STRING, std::vector<std::string> features_ = {}, uint32_t ir_min_ = 4,
        uint32_t ir_max_ = 4)
        : language(std::move(language_))
        , capabilities(std::move(capabilities_))
        , version(std::move(version_))
        , features(std::move(features_))
        , ir_min(ir_min_)
        , ir_max(ir_max_) {}

    std::string language;
    std::vector<Capability> capabilities;
    std::string version;
    std::vector<std::string> features;
    uint32_t ir_min = 4;
    uint32_t ir_max = 4;
};

// Parse the `[[import]]` section of a `.abic.toml`. `expected_language` must
// match the declared language (empty accepts any). Returns false and fills `e`
// on error.
bool config_load(const std::string &path, const std::string &expected_language, Config &c, std::string &e);

// Extract a `"key":"value"` string field from one JSONL request line.
std::string json_value(const std::string &line, const char *key);

// Run an `amc-<language>` provider executable: either one-shot
// `<capability> <input> <output>` or the `--ipc` JSONL loop.
int run_provider(int argc, char **argv, const Provider &provider);

// JSONL IPC loop shared by every language provider.
int ipc(const Provider &provider);

}   // namespace skl::amc::lang
