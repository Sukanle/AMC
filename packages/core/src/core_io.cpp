// The only core unit that touches the LLVM-backed file-support layer. Keeping
// it separate lets a host loader link `read_abix_bytes` / `abi_hash` without
// pulling libLLVM: the linker never reaches this object unless a caller asks
// for a path-based overload.
module;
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

#include "SKL/AMC/Private/Support/File.h"

namespace skl::mics::ct {}
namespace skl::mics::rt {}
namespace skl::mics::utils {}

module skl.amc.core;
import std.compat;

namespace skl::amc {

bool write_abix(const ABIModule &module, const std::string &path, std::string &error) {
    std::vector<uint8_t> bytes;
    if (!write_abix_bytes(module, bytes, error)) return false;
    if (auto err = support::write_binary_file(path, bytes)) {
        error = "cannot write output: " + path + ": " + support::error_message(std::move(err));
        return false;
    }
    return true;
}

bool read_abix(const std::string &path, ABIModule &module, std::string &error) {
    error.clear();
    auto bytes_or = support::read_binary_file(path);
    if (!bytes_or) {
        error = "cannot open input: " + path + ": " + bytes_or.getError().message();
        return false;
    }
    const std::string_view view(reinterpret_cast<const char *>(bytes_or->data()), bytes_or->size());
    return read_abix_bytes(view, module, error);
}

}   // namespace skl::amc
