// Interface partition `pass_api` of skl.amc.pass.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"
#include <functional>
#include <string>
#include <utility>
#include <vector>

export module skl.amc.pass:pass_api;

import skl.amc.core;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;
import skl.abix.error;
import skl.abix.utils;

export namespace skl::amc::pass {

// A0 contract: passes own validation and IR transformation. Frontends and
// backends must not re-implement these checks. Passes mutate a working IR and
// report failures through the shared diagnostic list.
struct Context {
    uint32_t semantic_rules_version = 1;
    uint32_t abi_rules_version = 1;
    bool strict = true;
};

using PassFunction = std::function<bool(ir::Module &, Context &, diagnostics::DiagnosticList &)>;

struct Pass {
    std::string name;
    PassFunction run;
};

struct Pipeline {
    std::vector<Pass> passes;

    bool run(ir::Module &module, Context &context, diagnostics::DiagnosticList &diagnostics) const {
        for (const Pass &pass : passes) {
            if (!pass.run) continue;
            const size_t before = diagnostics::error_count(diagnostics);
            if (!pass.run(module, context, diagnostics)) {
                if (diagnostics::error_count(diagnostics) == before)
                    diagnostics::add_error(
                        diagnostics, "pass_failed", "pass", "pass failed without a diagnostic: " + pass.name);
                return false;
            }
            if (diagnostics::error_count(diagnostics) > before) return false;
        }
        return true;
    }
};

}   // namespace skl::amc::pass
