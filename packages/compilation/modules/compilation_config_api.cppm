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

// One `[[export]]` entry: output artifact and the optional symbol subset.
struct ExportSpec {
    std::filesystem::path output;
    std::vector<std::string> symbols;
};

// A4: configuration parsing shared by build/verify/generate. It is the first
// piece of the Compilation module; call sites should use this API rather than
// the CLI umbrella header.
bool parse_exports(const toml::table &table, std::vector<ExportSpec> &exports, std::string &error);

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
