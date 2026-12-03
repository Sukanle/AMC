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
#include "SKL/AMC/Frontend/Cpp/Cpp.h"

#include "SKL/AMC/Core/Core.h"
#include "SKL/AMC/Core/Generated.h"
#include "SKL/AMC/IR/CallAbi.h"
#include "SKL/AMC/Lang/Lang.h"
#include "SKL/AMC/Private/Frontend/Cpp/Extractor.h"
#include "SKL/AMC/Private/Frontend/Cpp/Thunks.h"
#include "SKL/AMC/Semantic/Identity.h"
#include "SKL/AMC/Semantic/Model.h"
#include "SKL/AMC/Semantic/Serialize.h"
#include "SKL/AMC/Semantic/Sync.h"
#include "SKL/AMC/Support/Process.h"

// The Clang resource directory detected at build time (`clang -print-resource-dir`).
// It is injected by CMake for the `amc-cpp` target; empty if unavailable.
#ifndef ABIX_CLANG_RESOURCE_DIR
#  define ABIX_CLANG_RESOURCE_DIR ""
#endif

#include <clang/AST/ASTConsumer.h>
#include <clang/Tooling/CompilationDatabase.h>
#include <clang/Tooling/JSONCompilationDatabase.h>
#include <clang/Tooling/Tooling.h>

#include <llvm/ADT/SmallString.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/Path.h>
#include <llvm/TargetParser/Host.h>
#include <llvm/TargetParser/Triple.h>

#include <fmt/format.h>

#include <algorithm>
#include <cstdlib>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace skl::amc::lang::cpp {
namespace {

namespace frontend = frontend::cpp;

// The C++ frontend parses with Clang, so the compiler target (not just the
// artifact's `[target]` facts) decides the mangled symbols. Record what Clang
// actually used and fail when it disagrees with an explicit request or with the
// declared target.
struct TargetProbe {
    std::string triple;
    bool observed = false;
    std::string error;
};

bool record_target_facts(clang::ASTContext &ctx, amc::ABIModule &module, std::string &error) {
    const llvm::Triple triple(ctx.getTargetInfo().getTriple());
    amc::lang::TargetFacts facts;
    if (!amc::lang::target_facts_from_triple(triple.str(), facts, error)) return false;
    const unsigned pointer_bits = ctx.getTargetInfo().getPointerWidth(clang::LangAS::Default);
    if (pointer_bits != static_cast<uint32_t>(facts.pointer_bits)) {
        error = fmt::format(
            "AMC supports 64-bit targets only; the compiler targets {}-bit `{}`", pointer_bits, triple.str());
        return false;
    }
    const uint32_t endianness = ctx.getTargetInfo().isLittleEndian() ? 1u : 2u;
    if (endianness != static_cast<uint32_t>(facts.endianness)) {
        error = fmt::format("target `{}` is not little-endian; AMC does not model big-endian layouts", triple.str());
        return false;
    }
    uint32_t arch = 0, os = 0;
    if (!amc::lang::abix_arch(facts.arch, arch) || !amc::lang::abix_os(facts.os, os)) {
        error = fmt::format("target `{}` cannot be encoded in an ABIX artifact", triple.str());
        return false;
    }
    module.arch = arch;
    module.os = os;
    module.pointer_bits = static_cast<uint32_t>(facts.pointer_bits);
    module.endianness = static_cast<uint32_t>(facts.endianness);
    module.target_abi = static_cast<uint32_t>(facts.target_abi);
    module.compiler = 1;   // clang
    module.calling_convention = module.os == 1 ? 1u : (module.arch == 1 ? 2u : 0u);
    return true;
}

bool same_cxx_abi(const llvm::Triple &requested, const llvm::Triple &actual) {
    if (requested.getArch() != actual.getArch() || requested.getOS() != actual.getOS()) return false;
    // Windows has two C++ ABIs with different mangling. Comparing only the OS
    // would accept an MSVC request satisfied by a MinGW command line.
    if (requested.isOSWindows()
        && actual.isOSWindows()
        && requested.isWindowsMSVCEnvironment() != actual.isWindowsMSVCEnvironment())
        return false;
    return true;
}

class Consumer : public clang::ASTConsumer {
public:
    Consumer(const std::set<std::string> &w, amc::ABIModule &m, const std::vector<amc::lang::AdaptDecl> &a,
        std::vector<frontend::NativeAdapt> &out, amc::semantic::SemanticModule &s,
        std::vector<frontend::UnsupportedDecl> &u, std::string base, TargetProbe &p)
        : wanted(w)
        , module(m)
        , adapts(a)
        , adaptations(out)
        , semantic(s)
        , unsupported(u)
        , source_base(std::move(base))
        , probe(p) {}
    void HandleTranslationUnit(clang::ASTContext &c) override {
        if (amc::lang::cancellation_requested()) return;
        const std::string observed = c.getTargetInfo().getTriple().str();
        if (!probe.observed) {
            probe.triple = observed;
            probe.observed = true;
        } else if (probe.triple != observed && probe.error.empty()) {
            probe.error =
                fmt::format("translation units disagree on the compiler target: `{}` vs `{}`", probe.triple, observed);
        }
        if (probe.error.empty() && !record_target_facts(c, module, probe.error)) return;
        frontend::Extractor x(c, wanted, module, adapts, adaptations, semantic, unsupported, source_base);
        x.TraverseDecl(c.getTranslationUnitDecl());
    }

private:
    const std::set<std::string> &wanted;
    amc::ABIModule &module;
    const std::vector<amc::lang::AdaptDecl> &adapts;
    std::vector<frontend::NativeAdapt> &adaptations;
    amc::semantic::SemanticModule &semantic;
    std::vector<frontend::UnsupportedDecl> &unsupported;
    std::string source_base;
    TargetProbe &probe;
};
class Action : public clang::ASTFrontendAction {
public:
    Action(const std::set<std::string> &w, amc::ABIModule &m, const std::vector<amc::lang::AdaptDecl> &a,
        std::vector<frontend::NativeAdapt> &out, amc::semantic::SemanticModule &s,
        std::vector<frontend::UnsupportedDecl> &u, std::string base, TargetProbe &p)
        : wanted(w)
        , module(m)
        , adapts(a)
        , adaptations(out)
        , semantic(s)
        , unsupported(u)
        , source_base(std::move(base))
        , probe(p) {}
    std::unique_ptr<clang::ASTConsumer> CreateASTConsumer(clang::CompilerInstance &, clang::StringRef) override {
        return std::make_unique<Consumer>(
            wanted, module, adapts, adaptations, semantic, unsupported, source_base, probe);
    }

private:
    const std::set<std::string> &wanted;
    amc::ABIModule &module;
    const std::vector<amc::lang::AdaptDecl> &adapts;
    std::vector<frontend::NativeAdapt> &adaptations;
    amc::semantic::SemanticModule &semantic;
    std::vector<frontend::UnsupportedDecl> &unsupported;
    std::string source_base;
    TargetProbe &probe;
};
class Factory : public clang::tooling::FrontendActionFactory {
public:
    Factory(const std::set<std::string> &w, amc::ABIModule &m, const std::vector<amc::lang::AdaptDecl> &a,
        std::vector<frontend::NativeAdapt> &out, amc::semantic::SemanticModule &s,
        std::vector<frontend::UnsupportedDecl> &u, std::string base, TargetProbe &p)
        : wanted(w)
        , module(m)
        , adapts(a)
        , adaptations(out)
        , semantic(s)
        , unsupported(u)
        , source_base(std::move(base))
        , probe(p) {}
    std::unique_ptr<clang::FrontendAction> create() override {
        return std::make_unique<Action>(wanted, module, adapts, adaptations, semantic, unsupported, source_base, probe);
    }

private:
    const std::set<std::string> &wanted;
    amc::ABIModule &module;
    const std::vector<amc::lang::AdaptDecl> &adapts;
    std::vector<frontend::NativeAdapt> &adaptations;
    amc::semantic::SemanticModule &semantic;
    std::vector<frontend::UnsupportedDecl> &unsupported;
    std::string source_base;
    TargetProbe &probe;
};

}   // namespace

int run_frontend(const char *config_path, const char *output_path) {
    if (amc::lang::cancellation_requested()) return amc::lang::kCapabilityCancelled;
    amc::lang::Config c;
    std::string e;
    if (!amc::lang::config_load(config_path, "cpp", c, e)) {
        fmt::print(stderr, "{}\n", e);
        return EXIT_FAILURE;
    }
    llvm::SmallString<256> config_path_abs(config_path);
    if (const std::error_code ec = llvm::sys::fs::make_absolute(config_path_abs)) {
        fmt::print(stderr, "cannot resolve {}: {}\n", config_path, ec.message());
        return EXIT_FAILURE;
    }
    llvm::SmallString<256> base(config_path_abs);
    llvm::sys::path::remove_filename(base);
    if (!c.db.empty() && llvm::sys::path::is_relative(c.db)) {
        llvm::SmallString<256> db_path(base);
        llvm::sys::path::append(db_path, c.db);
        c.db = db_path.str().str();
    }
    // `[[import]].triple` is the single compiler-target source. When it is
    // absent, a compile database may carry the target; otherwise the toolchain
    // default is used. `[target]` only holds optional data-model assertions.
    const bool explicit_triple = !c.target.triple.empty();
    std::string requested_triple;
    if (explicit_triple || c.db.empty()) {
        amc::lang::TargetFacts expected;
        std::string target_error;
        if (!amc::lang::resolve_target_spec(c.target, expected, target_error)) {
            fmt::print(stderr, "{}\n", target_error);
            return EXIT_FAILURE;
        }
        requested_triple = c.target.triple;
    }
    if (!requested_triple.empty()) {
        const auto is_target_flag = [](const std::string &flag) {
            return flag == "-target"
                || flag == "--target"
                || flag.rfind("-target=", 0) == 0
                || flag.rfind("--target=", 0) == 0;
        };
        for (const auto &flag : c.flags) {
            if (is_target_flag(flag)) {
                fmt::print(stderr,
                    "[[import]].triple conflicts with a compiler target in [[import]].flags; "
                    "declare the target once\n");
                return EXIT_FAILURE;
            }
        }
    }
    // Clang needs absolute paths, but `c.files` is left exactly as declared:
    // `expose_thunks` emits it verbatim into the generated `#include`, so a
    // declared relative path stays relative instead of leaking a machine-
    // specific absolute prefix. Only the tool file list is resolved here.
    std::vector<std::string> tool_files;
    tool_files.reserve(c.files.size());
    for (const auto &f : c.files) {
        if (llvm::sys::path::is_relative(f)) {
            llvm::SmallString<256> path(base);
            llvm::sys::path::append(path, f);
            tool_files.push_back(path.str().str());
        } else {
            tool_files.push_back(f);
        }
    }
#if defined(__APPLE__)
    append_macos_sysroot(c.flags);
#else
    append_clang_resource_dir(c.flags);
#endif
    std::string db_error;
    std::unique_ptr<clang::tooling::CompilationDatabase> db;
    if (!c.db.empty())
        db = clang::tooling::JSONCompilationDatabase::loadFromFile(
            c.db, db_error, clang::tooling::JSONCommandLineSyntax::AutoDetect);
    else
        db = std::make_unique<clang::tooling::FixedCompilationDatabase>(base.str(), c.flags);
    if (!db) {
        fmt::print(stderr, "{}\n", db_error);
        return EXIT_FAILURE;
    }
    std::set<std::string> wanted(c.symbols.begin(), c.symbols.end());
    // An exposed type and its methods must be recorded even when they are not
    // explicit export symbols: the generator needs their layout and signatures.
    for (const auto &expose : c.exposed) {
        wanted.insert(expose.type);
        for (const auto &method : expose.methods)
            wanted.insert(expose.type + "::" + method);
    }
    amc::ABIModule module;
    module.package_name = "cpp";
    module.validation = static_cast<uint32_t>(c.validation);
    amc::semantic::SemanticModule semantic;
    semantic.package_name = "cpp";
    semantic.rules_version = amc::semantic::semantic_rules_version;

    // Generic instantiation protocol, stage A/B: AMC coordinates the request and
    // the C++ frontend (Clang/Sema) performs the instantiation and constraint
    // check. We force it with an anchor translation unit that requires each
    // requested instantiation to be complete, so a constraint failure surfaces
    // as a normal compiler diagnostic instead of a silent opaque record.
    std::string anchor_path;
    std::string anchor;
    if (!c.instantiations.empty()) {
        // The anchor lives in `base/.amc/`, so it needs the resolved paths.
        for (const auto &file : tool_files)
            anchor += "#include \"" + file + "\"\n";
        for (const auto &inst : c.instantiations) {
            std::string concrete = inst.template_name + "<";
            for (size_t i = 0; i < inst.args.size(); ++i) {
                if (i != 0) concrete += ", ";
                concrete += inst.args[i];
            }
            concrete += ">";
            if (!inst.as.empty()) anchor += "using " + inst.as + " = " + concrete + ";\n";
            anchor += "static_assert(sizeof(" + concrete + ") > 0, \"abix instantiate\");\n";
        }
        // Several `amc` processes may analyze files in the same directory.
        // Give each invocation its own virtual anchor so diagnostics, depfiles
        // and ClangTool state never observe another process's anchor.
        llvm::SmallString<256> anchor_file(base);
        const std::string anchor_name = "instantiate-" + amc::support::unique_process_suffix() + ".hpp";
        llvm::sys::path::append(anchor_file, ".amc", anchor_name);
        anchor_path = anchor_file.str().str();
        llvm::SmallString<256> anchor_dir(base);
        llvm::sys::path::append(anchor_dir, ".amc");
        if (const std::error_code ec = llvm::sys::fs::create_directories(anchor_dir)) {
            fmt::print(stderr, "cannot create {}: {}\n", anchor_dir.str().str(), ec.message());
            return EXIT_FAILURE;
        }
        tool_files = {anchor_path};
    }

    std::vector<frontend::NativeAdapt> adaptations;
    std::vector<frontend::UnsupportedDecl> unsupported;
    TargetProbe probe;
    Factory factory(wanted, module, c.adaptations, adaptations, semantic, unsupported, base.str().str(), probe);
    clang::tooling::ClangTool tool(*db, tool_files);
    if (!anchor_path.empty()) tool.mapVirtualFile(anchor_path, anchor);
    // Report the include closure so AMC's instantiation cache can invalidate on
    // any dependency (including headers it does not otherwise know about). The
    // depfile is written next to the artifact as `<output>.d`.
    const std::string depfile = std::string(output_path) + ".d";
    const std::string resource_dir = ABIX_CLANG_RESOURCE_DIR;
    tool.appendArgumentsAdjuster(
        [depfile, resource_dir, requested_triple](const clang::tooling::CommandLineArguments &cmd, llvm::StringRef) {
            clang::tooling::CommandLineArguments out;
            // Always parse as C++. Without this a bare `.h` is treated as a C header
            // and rejects `-std=c++17`. `cmd[0]` is the compiler word, so the `-x`
            // selector must come after it (before the flags and the input).
            if (!cmd.empty()) {
                out.push_back(cmd[0]);
                out.push_back("-x");
                out.push_back("c++");
                out.insert(out.end(), cmd.begin() + 1, cmd.end());
            } else {
                out = cmd;
            }
            // Append the requested target last so it wins over a target that a
            // compile database may carry. The AST target is checked below.
            if (!requested_triple.empty()) {
                out.push_back("-target");
                out.push_back(requested_triple);
            }
            // Point the driver at its builtin headers (<stddef.h>, ...). ClangTool
            // does not locate the resource directory on its own, so a header that
            // includes <stddef.h> fails with "file not found".
            if (!resource_dir.empty()) out.push_back("-resource-dir=" + resource_dir);
            // Report the include closure so AMC's instantiation cache can invalidate
            // on any dependency (including headers it does not otherwise know about).
            out.push_back("-MD");
            out.push_back("-MF" + depfile);
            out.push_back("-MT");
            out.push_back(depfile);
            return out;
        });
    if (tool.run(&factory) != 0) {
        fmt::print(stderr, "clang analysis failed\n");
        return EXIT_FAILURE;
    }
    if (!probe.error.empty()) {
        fmt::print(stderr, "{}\n", probe.error);
        return EXIT_FAILURE;
    }
    // A compile database can carry its own target; make sure the one Clang
    // actually used is the one this import declared. This is also the guard
    // against silently recording Itanium symbols for an MSVC DLL.
    if (!probe.observed) {
        fmt::print(stderr, "the C++ frontend produced no translation unit target facts\n");
        return EXIT_FAILURE;
    }
    if (!requested_triple.empty()
        && !same_cxx_abi(llvm::Triple(llvm::Triple::normalize(requested_triple)), llvm::Triple(probe.triple))) {
        fmt::print(stderr,
            "the compiler used target `{}`, not the requested [[import]].triple `{}`; "
            "remove the conflicting target from the compile database or flags\n",
            probe.triple, requested_triple);
        return EXIT_FAILURE;
    }
    {
        // Validate the optional [target] assertions against the facts Clang
        // actually used, including the compile-database path where no explicit
        // triple was supplied.
        amc::lang::TargetSpec actual_spec = c.target;
        actual_spec.triple = probe.triple;
        amc::lang::TargetFacts actual_facts;
        std::string target_error;
        if (!amc::lang::resolve_target_spec(actual_spec, actual_facts, target_error)) {
            fmt::print(stderr, "{}\n", target_error);
            return EXIT_FAILURE;
        }
        (void)actual_facts;
    }
    if (amc::lang::cancellation_requested()) return amc::lang::kCapabilityCancelled;
    // The import symbol list is a contract. A listed declaration that the
    // frontend did not record is an error, not an empty selection: a typo, a
    // rename or a declaration removed by conditional compilation must not
    // silently shrink the artifact while the build stays green.
    if (!amc::resolve_symbols(module, c.symbols, e)) {
        fmt::print(stderr, "{}\n", e);
        return EXIT_FAILURE;
    }
    // Fail closed: a construct the ABI model cannot represent must not be
    // silently omitted. `[[ignore]]` is the explicit opt-out; without it the
    // provider reports every skipped declaration (file:line:column + reason)
    // and refuses to write an artifact.
    if (!unsupported.empty()) {
        std::set<std::string> matched;
        std::vector<frontend::UnsupportedDecl> fatal;
        const auto accept_layout = [&](const frontend::UnsupportedDecl &entry) {
            if (!entry.is_record_layout) return;
            for (auto &type : module.types) {
                if (!(type.id == entry.type_id)) continue;
                // A signed-off union/packed record is still not projected as a
                // field-by-field struct. Keep its exact size/alignment by
                // turning it into an opaque blob; no stale overlapping offsets
                // survive into the artifact.
                type.field_count = 0;
                const std::vector<amc::Field> no_fields;
                type.layout_hash = amc::canonical_layout_hash(module, type, no_fields);
                break;
            }
        };
        for (const auto &entry : unsupported) {
            bool ignored = false;
            for (const auto &ignore : c.ignored) {
                if (entry.declaration == ignore.declaration
                    || entry.declaration.compare(0, ignore.declaration.size() + 2, ignore.declaration + "::") == 0) {
                    matched.insert(ignore.declaration);
                    accept_layout(entry);
                    ignored = true;
                    break;
                }
            }
            if (!ignored) fatal.push_back(entry);
        }
        for (const auto &ignore : c.ignored)
            if (matched.count(ignore.declaration) == 0)
                fmt::print(stderr, "warning: [[ignore]] declaration `{}` matched no unsupported construct\n",
                    ignore.declaration);
        if (!fatal.empty()) {
            std::sort(fatal.begin(), fatal.end(), [](const auto &l, const auto &r) {
                return std::tie(l.file, l.line, l.column, l.declaration)
                     < std::tie(r.file, r.line, r.column, r.declaration);
            });
            // Several translation units can include the same header; each
            // Extractor has its own seen-set, so collapse the cross-TU repeats.
            fatal.erase(std::unique(fatal.begin(), fatal.end(),
                            [](const auto &l, const auto &r) {
                                return l.declaration == r.declaration
                                    && l.file == r.file
                                    && l.line == r.line
                                    && l.column == r.column
                                    && l.reason == r.reason;
                            }),
                fatal.end());
            for (const auto &entry : fatal) {
                if (!entry.file.empty()) fmt::print(stderr, "{}:{}:{}: ", entry.file, entry.line, entry.column);
                fmt::print(stderr, "error: unsupported ABI construct `{}`: {}\n", entry.declaration, entry.reason);
            }
            fmt::print(stderr,
                "amc: {} unsupported construct(s); refusing to write an artifact that silently omits them.\n"
                "Declare `[[ignore]] declaration = \"<name>\"` in {} to accept a construct explicitly.\n",
                fatal.size(), config_path);
            return EXIT_FAILURE;
        }
    }
    frontend::ThunkEmitter emitter(module, c, adaptations, base, semantic);
    if (!emitter.run(e)) {
        fmt::print(stderr, "{}\n", e);
        return EXIT_FAILURE;
    }
    // Complete the semantic view after thunk registration: every ABI type and
    // function now has a semantic counterpart with a direct `abi_type` /
    // `abi_signature` link, so lowering does not have to re-identify entities
    // by spelling.
    amc::semantic::synchronize_from_abi(module, semantic);
    if (amc::lang::cancellation_requested()) return amc::lang::kCapabilityCancelled;
    amc::ir::recompute_call_abi(module);
    if (!amc::write_abix(module, output_path, e)) {
        fmt::print(stderr, "{}\n", e);
        return EXIT_FAILURE;
    }
    if (!semantic.types.empty()
        || !semantic.functions.empty()
        || !semantic.records.empty()
        || !semantic.templates.empty()
        || !semantic.instances.empty()
        || !semantic.ownership.empty()) {
        const std::string semantic_path = std::string(output_path) + ".semantic";
        if (!amc::semantic::write_semantic_json(semantic, semantic_path, e)) {
            fmt::print(stderr, "{}\n", e);
            return EXIT_FAILURE;
        }
    }
    return EXIT_SUCCESS;
}
}   // namespace skl::amc::lang::cpp
