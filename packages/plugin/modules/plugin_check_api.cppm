// Interface partition `check_api` of skl.amc.plugin.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.plugin:check_api;
import std.compat;

import skl.amc.core;

export namespace skl::amc::plugin {

// One artifact the check may resolve a dependency to. `path` is only used for
// diagnostics; the graph itself is a pure function of the modules.
struct PluginArtifactRef {
    const ABIModule *module = nullptr;
    std::string path;
};

struct PluginGraphOptions {
    // Explicit host for the checked artifact (`--host`). It must also appear in
    // `candidates`; the pointer identifies which entry is authoritative.
    const ABIModule *host = nullptr;
    // `--build-id`: when present, every t4 node must carry this exact BuildID.
    bool has_build_id = false;
    Hash128 build_id{};
};

// Check the plugin graph rooted at `root` against the ABIX 0.7.0 rules:
// manifest structure and capacity, dependency existence, module-version ranges,
// ABI pin, capability provability, cycles, duplicate modules and tier/build-id
// pinning. Diagnostics use the `amc.diagnostics/1` model and ABIX's
// `PluginError` names as codes. Returns true when no error was produced; a
// partially resolved graph still reports every issue it can prove.
bool check_plugin_graph(const ABIModule &root, std::string_view root_path,
    const std::vector<PluginArtifactRef> &candidates, const PluginGraphOptions &options,
    diagnostics::DiagnosticList &diagnostics);

}   // namespace skl::amc::plugin
