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
import skl.amc.frontend;

import skl.amc.lang;
import skl.amc.core;

#include <utility>
#include <cstdint>

#include <clang/Basic/Version.h>

#include <format>
#include <print>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#if !defined(_WIN32)
#  include <llvm/ADT/SmallString.h>
#  include <llvm/Support/FileSystem.h>
#  include <llvm/Support/Path.h>
#  include <cstring>
#endif
#if defined(__linux__)
#  include <link.h>
#elif defined(__APPLE__)
#  include <mach-o/dyld.h>
#endif
#if defined(__APPLE__)
#  include <unistd.h>
#endif

#ifndef ABIX_CLANG_RESOURCE_DIR
#  define ABIX_CLANG_RESOURCE_DIR ""
#endif

namespace skl::amc::lang::cpp {

const char * const kClangResourceDir = ABIX_CLANG_RESOURCE_DIR;

namespace {

// First run of digits in `text`, as a number.
std::optional<unsigned> leading_number(std::string_view text) {
    size_t index = 0;
    while (index < text.size() && !std::isdigit(static_cast<unsigned char>(text[index])))
        ++index;
    if (index == text.size()) return std::nullopt;
    unsigned value = 0;
    while (index < text.size() && std::isdigit(static_cast<unsigned char>(text[index]))) {
        value = value * 10 + static_cast<unsigned>(text[index] - '0');
        ++index;
    }
    return value;
}

// The second number of a dotted version ("23.1.5" -> 1), when there is one.
std::optional<unsigned> second_number(std::string_view text) {
    const size_t first = text.find_first_of("0123456789");
    if (first == std::string_view::npos) return std::nullopt;
    const size_t dot = text.find('.', first);
    if (dot == std::string_view::npos) return std::nullopt;
    return leading_number(text.substr(dot + 1));
}

#if !defined(_WIN32)
// Where the libclang-cpp this process loaded actually lives.
//
// `dladdr` is not enough: the address of an imported function is a PLT stub in
// the executable, so it names the executable rather than the library. Ask the
// loader which objects it mapped instead.
std::string loaded_libclang_cpp_path() {
    std::string found;
#  if defined(__linux__)
    dl_iterate_phdr(
        [](struct dl_phdr_info *info, size_t, void *data) -> int {
            if (info->dlpi_name != nullptr && std::strstr(info->dlpi_name, "libclang-cpp") != nullptr) {
                *static_cast<std::string *>(data) = info->dlpi_name;
                return 1;
            }
            return 0;
        },
        &found);
#  elif defined(__APPLE__)
    for (uint32_t i = 0; i < _dyld_image_count(); ++i) {
        const char *name = _dyld_get_image_name(i);
        if (name != nullptr && std::strstr(name, "libclang-cpp") != nullptr) {
            found = name;
            break;
        }
    }
#  endif
    return found;
}

// The resource directory that belongs to the libclang-cpp this process actually
// loaded: `<prefix>/lib/libclang-cpp.so.<major>` -> `<prefix>/lib/clang/<major>`.
//
// A prebuilt binary cannot bake this in -- the builder's prefix does not exist
// on the machine that runs it -- and a host LLVM may live anywhere (Homebrew's
// keg, /usr/lib/llvm-23, /usr). The loaded library's own directory is the one
// prefix that is true by construction.
std::string resource_dir_beside_loaded_clang() {
    std::string lib_path = loaded_libclang_cpp_path();
    if (lib_path.empty()) return {};
    // The adapter links the libraries by symlink; derive the prefix from the
    // file the loader actually maps, not from the link farm's path.
    {
        llvm::SmallString<256> real;
        if (!llvm::sys::fs::real_path(lib_path, real)) lib_path = real.str().str();
    }

    // `clang version 23.1.5 (...)` -> 23
    const std::string linked = clang::getClangFullVersion();
    const size_t version_at = linked.find("version ");
    if (version_at == std::string::npos) return {};
    const std::optional<unsigned> linked_major = leading_number(linked.substr(version_at + 8));
    if (!linked_major) return {};

    llvm::SmallString<128> lib(lib_path);
    llvm::sys::path::remove_filename(lib);   // <prefix>/lib/
    llvm::SmallString<128> prefix(lib);
    llvm::sys::path::remove_filename(prefix);   // <prefix>/

    llvm::SmallString<128> candidate(prefix);
    llvm::sys::path::append(candidate, "lib", "clang", std::to_string(*linked_major));
    llvm::SmallString<128> probe(candidate);
    llvm::sys::path::append(probe, "include", "stddef.h");
    if (!llvm::sys::fs::exists(probe)) return {};
    return candidate.str().str();
}
#endif

}   // namespace

std::string clang_resource_dir() {
    if (const char *from_env = std::getenv("AMC_CLANG_RESOURCE_DIR"); from_env && *from_env) return from_env;
#if !defined(_WIN32)
    if (std::string beside = resource_dir_beside_loaded_clang(); !beside.empty()) return beside;
#endif
    return kClangResourceDir;
}

std::string clang_resource_dir_problem() {
    const std::string resolved = clang_resource_dir();
    if (resolved.empty()) {
        std::print(stderr,
            "warning: no clang resource directory; set AMC_CLANG_RESOURCE_DIR or rebuild with one. "
            "clang's built-in headers (stdarg.h, etc.) may not be found.\n");
        return {};
    }

    // `clang version 23.1.5 (https://github.com/llvm/llvm-project.git ...)`
    const std::string linked = clang::getClangFullVersion();
    const size_t version_at = linked.find("version ");
    const std::optional<unsigned> linked_major =
        version_at == std::string::npos ? std::nullopt : leading_number(linked.substr(version_at + 8));

    const std::string_view directory{resolved};
    const size_t slash = directory.find_last_of('/');
    const std::string_view leaf = slash == std::string_view::npos ? directory : directory.substr(slash + 1);
    const std::optional<unsigned> directory_major = leading_number(leaf);

    if (!linked_major || !directory_major) {
        std::print(stderr,
            "warning: cannot compare clang version `{}` with resource directory `{}`; skipping the check.\n", linked,
            resolved);
        return {};
    }
    if (*linked_major != *directory_major) {
        return std::format(
            "clang resource directory `{}` belongs to LLVM {}, but the provider links LLVM {} (`{}`). "
            "Set AMC_CLANG_RESOURCE_DIR (or rebuild with ABIX_CLANG_RESOURCE_DIR) to the resource "
            "directory of the linked clang.",
            resolved, *directory_major, *linked_major, linked);
    }

    const std::optional<unsigned> linked_minor =
        version_at == std::string::npos ? std::nullopt : second_number(linked.substr(version_at + 8));
    const std::optional<unsigned> directory_minor = second_number(leaf);
    if (linked_minor && directory_minor && *linked_minor != *directory_minor) {
        std::print(stderr,
            "warning: clang resource directory `%s` is LLVM %u.%u, the provider links LLVM %u.%u; "
            "built-in headers may not match.\n",
            resolved.c_str(), *directory_major, *directory_minor, *linked_major, *linked_minor);
    }
    return {};
}

#if defined(__APPLE__)
// Derive the Homebrew LLVM installation prefix from the known resource-dir.
//   clang_resource_dir()  →  /opt/homebrew/opt/llvm/lib/clang/22
//   brew_prefix        →  /opt/homebrew/opt/llvm
//
// Returns the empty string when the prefix cannot be derived.
// On non-macOS platforms this always returns empty.
static std::string brew_llvm_prefix() {
    const std::string resource = clang_resource_dir();
    if (resource.empty()) return {};
    llvm::SmallString<128> pfx(resource);
    llvm::sys::path::remove_filename(pfx);
    llvm::sys::path::remove_filename(pfx);
    llvm::sys::path::remove_filename(pfx);
    llvm::SmallString<128> sanity(pfx);
    llvm::sys::path::append(sanity, "include", "c++", "v1");
    return access(sanity.c_str(), F_OK) == 0 ? pfx.c_str() : std::string{};
}

// Detect the macOS SDK path and append flags that mirror what the Clang
// driver would normally set when invoked from the command line.
//
// When loaded as a library (no config file is read), Clang does not
// automatically know its resource directory or the active SDK sysroot.
// This function fills those gaps.
//
// Include order (required by libc++ <stddef.h>):
//   1. libc++ headers  (Brew LLVM: -cxx-isystem via -nostdinc++)
//   2. Clang built-ins (via -resource-dir + -isystem)
//   3. System headers  (via -isysroot)
//
// The most important design rule is that **all three sets of headers must
// come from the same LLVM distribution**.  On macOS the default Xcode SDK
// ships its own libc++ at <sdk>/usr/include/c++/v1, but that version may
// be incompatible with the Homebrew LLVM's Clang built-in headers (e.g.
// std::string internal layout differs, leading to duplicate member errors).
//
// We therefore:
//   a. Derive the Homebrew LLVM prefix from the resource-dir known at
//      build time (clang_resource_dir());
//   b. Use -nostdinc++ to suppress the default C++ standard library search
//      (which would otherwise pick up the SDK's libc++);
//   c. Use -cxx-isystem to re-add only the Homebrew LLVM's own libc++.
//
// All three values are derived automatically: the resource directory is
// detected at build time via `clang -print-resource-dir` and injected through
// the ABIX_CLANG_RESOURCE_DIR compile definition; the SDK path is looked up
// at runtime from the SDKROOT environment variable or via xcrun.
void append_macos_sysroot(std::vector<std::string> &flags) {
    // ----- 1. Detect SDK path -------------------------------------------
    auto detect_sdk = []() -> std::string {
        if (const char *sdk = std::getenv("SDKROOT")) return sdk;
        FILE *fp = popen("xcrun --sdk macosx --show-sdk-path 2>/dev/null", "r");
        if (!fp) return {};
        char buf[4'096] = {0};
        std::string result;
        if (std::fgets(buf, sizeof(buf), fp)) result = buf;
        pclose(fp);
        while (!result.empty() && std::isspace(static_cast<unsigned char>(result.back())))
            result.pop_back();
        return result;
    };

    // ----- 2. Check for existing configuration ----------------------------
    // If the user (or the .abic.toml) already provides explicit sysroot or
    // a valid -isystem, don't override their choices.
    for (size_t i = 0; i < flags.size(); ++i) {
        const auto &f = flags[i];
        if (f == "-isysroot" || f.find("--sysroot") == 0) return;
        if (f == "-isystem" && i + 1 < flags.size()) {
            if (access(flags[i + 1].c_str(), F_OK) == 0) return;
        }
    }

    // ----- 3. Derive Homebrew LLVM prefix --------------------------------
    const std::string brew_prefix = brew_llvm_prefix();
    const bool have_brew_libcxx = !brew_prefix.empty();
    const std::string resource = clang_resource_dir();

    // ----- 4. macOS SDK setup --------------------------------------------
    //
    // Include order (all from the same LLVM distribution):
    //   1. libc++ headers   (Homebrew LLVM via -isystem)
    //   2. Clang built-ins  (<resource>/include via -isystem)
    //   3. System headers   (-isysroot)
    //
    // IMPORTANT: We use `-isystem` (NOT `-cxx-isystem`) for brew libc++.
    // In Clang's header search, `-isystem` paths are searched *before*
    // `-cxx-isystem` paths.  If we used `-cxx-isystem`, the resource-dir's
    // `-isystem` path would win over libc++, and `<stddef.h>` would fail
    // because it finds Clang's `<stddef.h>` instead of libc++'s wrapper.
    // ---------------------------------------------------------------------
    {
        std::string sdk = detect_sdk();
        if (!sdk.empty()) {
            // (a) libc++ – from Brew LLVM (compatible with our resource-dir)
            if (have_brew_libcxx) {
                llvm::SmallString<128> brew_libcxx(brew_prefix);
                llvm::sys::path::append(brew_libcxx, "include", "c++", "v1");
                flags.push_back("-nostdinc++");
                flags.push_back("-isystem");
                flags.push_back(brew_libcxx.c_str());
            }

            // (b) Clang built-in headers (stdarg.h, stddef.h, etc.)
            if (!resource.empty()) {
                flags.push_back("-resource-dir");
                flags.push_back(resource);
                llvm::SmallString<128> res_inc(resource);
                llvm::sys::path::append(res_inc, "include");
                if (access(res_inc.c_str(), F_OK) == 0) {
                    flags.push_back("-isystem");
                    flags.push_back(res_inc.c_str());
                }
            }

            // (c) SDK sysroot – system C headers, frameworks, etc.
            flags.push_back("-isysroot");
            flags.push_back(std::move(sdk));
        }
    }

    // ----- 5. Fallback (no SDK) ------------------------------------------
    // If no SDK is available, at least set the resource directory and
    // libc++ from the Brew LLVM prefix, so basic analysis still works.
    if (!flags.empty() && !std::ranges::contains(flags, "-resource-dir")) {
        // (a) libc++ from Brew LLVM (must use -isystem, not -cxx-isystem,
        //     because -cxx-isystem has lower priority than -isystem and
        //     would lose to the resource-dir's built-in headers below)
        if (have_brew_libcxx) {
            llvm::SmallString<128> brew_libcxx(brew_prefix);
            llvm::sys::path::append(brew_libcxx, "include", "c++", "v1");
            flags.push_back("-nostdinc++");
            flags.push_back("-isystem");
            flags.push_back(brew_libcxx.c_str());
        }

        // (b) Clang built-in headers
        if (!resource.empty()) {
            flags.push_back("-resource-dir");
            flags.push_back(resource);
            llvm::SmallString<128> res_inc(resource);
            llvm::sys::path::append(res_inc, "include");
            if (access(res_inc.c_str(), F_OK) == 0) {
                flags.push_back("-isystem");
                flags.push_back(res_inc.c_str());
            }
        }
    }
}
#endif

#if !defined(__APPLE__)
// Point the clang we are linked against at the resource directory detected at
// build time (`clang -print-resource-dir`, injected as ABIX_CLANG_RESOURCE_DIR).
// A `.abic.toml` used to spell this out by hand -- `-isystem
// /usr/lib/clang/22/include` -- which pins a toolchain version into a config
// file: it goes stale on the next upgrade, and on a case-insensitive filesystem
// it silently resolves a directory the source tree does not have. A config can
// still make its own choice by naming `-resource-dir` itself.
void append_clang_resource_dir(std::vector<std::string> &flags) {
    const std::string resource = clang_resource_dir();
    if (resource.empty()) return;
    for (const auto &f : flags) {
        if (f == "-resource-dir") return;
    }
    flags.push_back("-resource-dir");
    flags.push_back(resource);
}
#endif

}   // namespace skl::amc::lang::cpp
