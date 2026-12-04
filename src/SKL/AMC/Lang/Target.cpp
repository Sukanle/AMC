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
#include "SKL/AMC/Lang/Target.h"

#include <llvm/ADT/SmallString.h>
#include <llvm/ADT/SmallVector.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/MemoryBuffer.h>
#include <llvm/Support/Program.h>
#include <llvm/TargetParser/Host.h>

#include <fmt/format.h>

#include <optional>

namespace skl::amc::lang {

bool abix_arch(llvm::Triple::ArchType arch, uint32_t &value) {
    switch (arch) {
        case llvm::Triple::x86_64:  value = 0; return true;
        case llvm::Triple::aarch64: value = 1; return true;
        case llvm::Triple::riscv64: value = 2; return true;
        default:                    return false;
    }
}

bool abix_os(llvm::Triple::OSType os, uint32_t &value) {
    switch (os) {
        case llvm::Triple::Linux:  value = 0; return true;
        case llvm::Triple::Win32:  value = 1; return true;
        case llvm::Triple::MacOSX:
        case llvm::Triple::Darwin: value = 2; return true;
        default:                   return false;
    }
}

bool target_facts_from_triple(llvm::StringRef triple_text, TargetFacts &facts, std::string &error) {
    const llvm::Triple triple(llvm::Triple::normalize(triple_text));
    uint32_t encoded = 0;
    if (!abix_arch(triple.getArch(), encoded)) {
        error = fmt::format("unsupported target architecture in triple `{}`", triple.str());
        return false;
    }
    if (!abix_os(triple.getOS(), encoded)) {
        error = fmt::format("unsupported target OS in triple `{}`", triple.str());
        return false;
    }
    facts.arch = triple.getArch();
    facts.os = triple.getOS();
    // AMC currently models 64-bit little-endian targets only. Keeping the
    // derivation in one place means the frontends cannot disagree.
    facts.pointer_bits = PointerBits::Bits64;
    facts.endianness = Endianness::Little;
    facts.c_long_bits = facts.os == llvm::Triple::Win32 ? CLongBits::Bits32 : CLongBits::Bits64;
    // ABIX's target-abi field has no documented encoding; leave it unspecified
    // instead of inventing a mapping from the triple environment.
    facts.target_abi = TargetAbi::Unspecified;
    return true;
}

namespace {

std::string llvm_host_as_rust_triple() {
    const llvm::Triple triple(llvm::sys::getDefaultTargetTriple());
    if (triple.isOSWindows()) {
        const char *environment = triple.isWindowsMSVCEnvironment() ? "msvc" : "gnu";
        return fmt::format("{}-pc-windows-{}", triple.getArchName(), environment);
    }
    std::string spelling = triple.str();
    // LLVM's generic Linux host triple uses vendor `pc`
    // (`x86_64-pc-linux-gnu`), while rustc ships the same target as
    // `x86_64-unknown-linux-gnu`. Normalize the fallback spelling so a missing
    // rustc cannot make AMC forward a target rustc rejects.
    const std::string pc_linux = "-pc-linux-";
    const std::string unknown_linux = "-unknown-linux-";
    if (const auto position = spelling.find(pc_linux); position != std::string::npos)
        spelling.replace(position, pc_linux.size(), unknown_linux);
    return spelling;
}

std::string query_rustc_host() {
    llvm::SmallString<64> output;
    if (llvm::sys::fs::createTemporaryFile("amc-rust-host", "txt", output)) return {};
    std::optional<llvm::StringRef> redirects[3];
    redirects[1] = output.str();
    const llvm::SmallVector<llvm::StringRef, 1> arguments{"-vV"};
    std::string execute_error;
    const int status = llvm::sys::ExecuteAndWait("rustc", arguments, std::nullopt, redirects, 0, 0, &execute_error);
    std::string host;
    if (status == 0) {
        if (auto buffer = llvm::MemoryBuffer::getFile(output)) {
            llvm::StringRef text = (*buffer)->getBuffer();
            while (!text.empty()) {
                auto [line, rest] = text.split('\n');
                text = rest;
                llvm::StringRef value = line.trim();
                if (value.consume_front("host:")) {
                    host = value.trim().str();
                    break;
                }
            }
        }
    }
    llvm::sys::fs::remove(output);
    return host;
}

}   // namespace

std::string default_rust_triple() {
    static const std::string triple = [] {
        std::string host = query_rustc_host();
        if (!host.empty()) return host;
        return llvm_host_as_rust_triple();
    }();
    return triple;
}

bool resolve_target_spec(TargetSpec &spec, TargetFacts &facts, std::string &error) {
    std::string triple = spec.triple;
    if (triple.empty() || triple == "host") triple = llvm::sys::getDefaultTargetTriple();
    if (!target_facts_from_triple(triple, facts, error)) return false;
    if (spec.pointer_bits != PointerBits::Unspecified && spec.pointer_bits != facts.pointer_bits) {
        error = fmt::format("[[target]].pointer_bits={} does not match triple `{}` ({} bits)",
            static_cast<uint32_t>(spec.pointer_bits), llvm::Triple::normalize(triple),
            static_cast<uint32_t>(facts.pointer_bits));
        return false;
    }
    if (spec.c_long_bits != CLongBits::Unspecified) facts.c_long_bits = spec.c_long_bits;
    spec.triple = llvm::Triple::normalize(triple);
    return true;
}

}   // namespace skl::amc::lang
