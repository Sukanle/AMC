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
#ifndef AMC_QUERY_H
#define AMC_QUERY_H

#include "SKL/AMC/Core/Core.h"
#include "SKL/AMC/Export.h"
#include "SKL/AMC/IR/Verify.h"

#include <llvm/Support/raw_ostream.h>

#include <string>
#include <string_view>
#include <vector>

namespace skl::amc {

// AI-PS: the AMC query engine.
//
// `amc query` and the future MCP server share this layer so there is exactly
// one implementation of "find a type / find a function / compare two modules".
// Results are addressed by index into the ABIModule so callers can render
// text, JSON or a protocol message from the same data.

// Resolves a needle (exact name, then substring; or a 0x/32-hex TypeID) to
// type indices, in module order.
SKL_AMC_API std::vector<size_t> query_type_indices(const ABIModule &module, std::string_view needle);
SKL_AMC_API std::vector<size_t> query_function_indices(const ABIModule &module, std::string_view needle);

// Resolves a type id to its declared name, or nullptr when unknown.
SKL_AMC_API const Type *find_type_by_id(const ABIModule &module, Hash128 id);

SKL_AMC_API std::string query_types_text(
    const ABIModule &module, const std::vector<size_t> &indices, bool include_layout);
SKL_AMC_API std::string query_types_json(
    const ABIModule &module, const std::vector<size_t> &indices, bool include_layout, std::string_view needle);
SKL_AMC_API void query_types_json(const ABIModule &module, const std::vector<size_t> &indices, bool include_layout,
    std::string_view needle, llvm::raw_ostream &out);
SKL_AMC_API std::string query_functions_text(const ABIModule &module, const std::vector<size_t> &indices);
SKL_AMC_API std::string query_functions_json(
    const ABIModule &module, const std::vector<size_t> &indices, std::string_view needle);
SKL_AMC_API void query_functions_json(
    const ABIModule &module, const std::vector<size_t> &indices, std::string_view needle, llvm::raw_ostream &out);
// "Is `target` a safe replacement for `source`?" — strict: every type, layout,
// field set and function signature in `source` must exist unchanged in
// `target`. Additions in `target` are reported as drift too.
SKL_AMC_API std::string compatibility_query_text(
    const ABIModule &source, const ABIModule &target, const VerifyResult &result);
SKL_AMC_API std::string compatibility_query_json(
    const ABIModule &source, const ABIModule &target, const VerifyResult &result);
SKL_AMC_API void compatibility_query_json(
    const ABIModule &source, const ABIModule &target, const VerifyResult &result, llvm::raw_ostream &out);

}   // namespace skl::amc

#endif
