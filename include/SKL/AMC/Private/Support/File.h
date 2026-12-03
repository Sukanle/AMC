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

#include <llvm/ADT/ArrayRef.h>
#include <llvm/ADT/StringRef.h>
#include <llvm/Support/Error.h>
#include <llvm/Support/ErrorOr.h>

#include <cstdint>
#include <string>
#include <vector>

#include "SKL/AMC/Export.h"

namespace skl::amc::support {

// Portable file helpers built on LLVM Support. Paths are UTF-8/StringRef on
// every platform; callers never hand a std::filesystem::path to a std::string
// API (path::string_type is std::wstring on Windows).
SKL_AMC_API llvm::ErrorOr<std::string> read_text_file(llvm::StringRef path);
SKL_AMC_API llvm::ErrorOr<std::vector<uint8_t>> read_binary_file(llvm::StringRef path);

SKL_AMC_API llvm::Error write_text_file(llvm::StringRef path, llvm::StringRef text);
SKL_AMC_API llvm::Error write_binary_file(llvm::StringRef path, llvm::ArrayRef<uint8_t> bytes);

struct DirectoryEntryInfo {
    std::string path;
    uint64_t size = 0;
    int64_t modification_time = 0;   // nanoseconds since the Unix epoch
    bool directory = false;
};

SKL_AMC_API llvm::Error make_directories(llvm::StringRef path);
SKL_AMC_API bool path_exists(llvm::StringRef path);
SKL_AMC_API bool is_regular_file(llvm::StringRef path);
SKL_AMC_API bool is_directory(llvm::StringRef path);
SKL_AMC_API llvm::Error remove_path(llvm::StringRef path, bool recursive = false);
SKL_AMC_API llvm::Error rename_path(llvm::StringRef from, llvm::StringRef to);
SKL_AMC_API llvm::ErrorOr<uint64_t> file_size(llvm::StringRef path);
SKL_AMC_API llvm::ErrorOr<std::vector<DirectoryEntryInfo>> list_directory(llvm::StringRef path);

// Render an llvm::Error for the CLI's fail()/detail path and consume it.
SKL_AMC_API std::string error_message(llvm::Error error);

}   // namespace skl::amc::support
