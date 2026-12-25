// Interface partition `config_api` of skl.amc.compilation.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"
namespace toml {
inline namespace v3 {
class table;
}
}   // namespace toml

export module skl.amc.compilation:config_api;
import std.compat;

import skl.amc.core;
import skl.amc.backend;
import skl.amc.pass;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;
import skl.abix.error;
import skl.abix.utils;

export namespace skl::amc::compilation {

// One `[[expose]].output` entry: output artifact (the symbol subset is selected by the expose symbols).
struct ExportSpec {
    std::filesystem::path output;
    std::vector<std::string> symbols;
};

// A4: configuration parsing shared by build/verify/generate. It is the first
// piece of the Compilation module; call sites should use this API rather than
// the CLI umbrella header.
bool parse_exports(const toml::table &table, std::vector<ExportSpec> &exports, std::string &error);

// One consumer-side `bring` declaration read from the frontend sidecar.
struct BringDeclaration {
    std::string kind;   // function | type
    std::string name;   // C++ source name (or attribute name)
    std::string cpp_return;
    std::vector<std::string> cpp_params;
    std::string cpp_symbol;
    bool has_receiver = false;
    bool complete_type = false;
    bool explicit_attribute = false;
    std::string attr_name;
    std::string attr_symbol;
    std::vector<std::string> attr_params;
    bool has_attr_params = false;
    std::string attr_returns;
    bool has_attr_returns = false;
    uint64_t attr_size = 0;
    bool has_attr_size = false;
    uint32_t attr_align = 0;
    bool has_attr_align = false;
    uint64_t local_size = 0;
    uint32_t local_align = 0;
    std::string file;
    unsigned line = 0;
    unsigned column = 0;
    std::string attribute;
};

// Resolve `[[bring]].artifact` paths relative to the configuration directory.
std::vector<std::filesystem::path> bring_artifact_paths(
    const toml::table &table, const std::filesystem::path &source_base);

// Load the `<artifact>.bring.toml` sidecar written by the C++ frontend.
bool load_bring_declarations(
    const std::filesystem::path &sidecar, std::vector<BringDeclaration> &out, std::string &error);

// Validate consumer `bring` declarations against the target `.abix` artifacts
// and generate `generated/abix/bring.hpp` + `bring.cpp` (or `bring.cppm` for a
// C++ module interface input).
bool emit_cpp_bring_wrappers(const toml::table &config, const std::filesystem::path &source_base,
    const std::filesystem::path &bring_sidecar, const std::string &package_name, std::string &error);

// Filter a target artifact to the entities explicitly selected by bring
// declarations (`amc generate -p iwyu`). Signature dependency types are not
// pulled in automatically.
bool filter_iwyu_module(const toml::table &config, const std::filesystem::path &source_base,
    const std::filesystem::path &bring_sidecar, amc::ABIModule &module, std::string &error);

// Resolve `[[interface]]` / `[[implements]]` declarations. `interface_ref =
// "<artifact>#<Interface>"` binds a concrete type to an interface declared by a
// host artifact: the host's identity and method signatures are copied, never
// re-derived, so a capability carries the host's `interface_id`. Relative
// artifact paths are resolved against `source_base`.
bool resolve_interfaces(
    const toml::table &table, ABIModule &module, const std::filesystem::path &source_base, std::string &error);

// Parse `[plugin]`, `[[requires]]` and `[[provides]]` with the ABIX 0.7.0 value
// domain: strict semver triples, bounded counts, known keys only and a known
// enum value for every policy field. Returns with `policy.present == false`
// when `[plugin]` is absent; a leaf module is legal.
bool parse_plugin_policy(const toml::table &table, PluginPolicy &policy, std::string &error);

// Resolve `[[provides]].interface` against the artifact's own `[[interface]]`
// records. Run after `parse_plugin_policy` and interface resolution: a
// capability that this artifact cannot prove is an error, never a guess.
bool bind_plugin_interfaces(const PluginPolicy &policy, const ABIModule &module, std::string &error);

}   // namespace skl::amc::compilation
