// Interface partition `manifest_api` of skl.amc.plugin.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.plugin:manifest_api;
import std.compat;

import skl.amc.core;

export namespace skl::amc::plugin {

// Parse a strict `major.minor.patch` triple. Pre-release and build metadata are
// rejected because ABIX's `abix_semver` has no field for them.
bool parse_semver(std::string_view text, SemVer &version, std::string &error, const char *field);

// Emit a C translation unit that defines `abix_plugin_query` from the
// `[plugin]` / `[[requires]]` / `[[provides]]` policy recorded on `module`.
//
// `host` is the host artifact the module targets. It supplies the dependency
// name and the interface identities: a capability uses the host's
// `interface_id`, never a locally recomputed hash. Pass nullptr only for a
// module with no `[[requires]]`; capabilities then fall back to the local
// interface identity.
//
// The output only uses the ABIX 0.7.0 C header (`Manifest.h`) and AMC's
// `Plugin/Extension.h`; it never mentions an AMC C++ type. It is a pure
// function of its inputs, so the same artifacts produce the same bytes.
bool emit_plugin_manifest(const ABIModule &module, const ABIModule *host, std::string &source, std::string &error);

}   // namespace skl::amc::plugin
