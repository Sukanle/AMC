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

// A module unit's textual includes live in the global module fragment: the
// `module` declaration has to be the first thing in the module purview, so the
// includes come before it, under `module;`.
module;

#include "SKL/AMC/Macros.h"

#include <stdint.h>

#include <format>
#include <string>
#include <vector>

module skl.amc.dump;
import skl.amc.core;

namespace skl::amc::dump {

using namespace skl::amc::util;

void write_json_primitive_abi(const amc::Type &type, std::string &output) {
    const uint32_t width = (type.primitive_abi & amc::primitive_width_mask) >> amc::primitive_width_shift;
    output += "{\"kind\": ";
    json_string(output, primitive_kind_name(type.primitive_abi));
    output += ", \"width\": ";
    output += std::format("{}", width);
    output += ", \"signed\": ";
    output += ((type.primitive_abi & amc::primitive_signed_bit) != 0 ? "true" : "false");
    output += ", \"float_format\": ";
    json_string(output, float_format_name(type.primitive_abi));
    output += "}";
}

void write_json_operations(const std::vector<amc::MapOperation> &operations, std::string &output) {
    output += "[";
    for (size_t i = 0; i < operations.size(); ++i) {
        if (i) output += ", ";
        const auto &operation = operations[i];
        output += "{\"opcode\": ";
        json_string(output, map_opcode_name(operation.opcode));
        output += ", \"source_field\": ";
        output += std::format("{}", operation.source_field);
        output += ", \"target_field\": ";
        output += std::format("{}", operation.target_field);
        output += ", \"source_offset\": ";
        output += std::format("{}", operation.source_offset);
        output += ", \"target_offset\": ";
        output += std::format("{}", operation.target_offset);
        output += ", \"byte_count\": ";
        output += std::format("{}", operation.byte_count);
        output += ", \"auxiliary\": ";
        json_string(output, hash_hex(operation.auxiliary));
        output += "}";
    }
    output += "]";
}

void write_json(const amc::ABIModule &module, std::string &output) {
    output += "{\n";
    indent(output, 1);
    output += "\"artifact\": {\"format_version\": ";
    output += std::format("{}", static_cast<unsigned>(SKL_ABIX_FORMAT_VERSION));
    output += ", \"hash_algorithm\": 0, \"layout_encoding_version\": ";
    output += std::format("{}", module.layout_encoding_version);
    output += ", \"validation\": ";
    json_string(output, module.validation == 0 ? "none" : (module.validation == 2 ? "debug" : "boundary"));
    output +=
        ", \"sections\": [\"strings\", \"identity\", \"target\", \"types\", \"fields\", "
        "\"functions\", \"parameters\", \"symbols\", \"hash_descriptor\", "
        "\"hash_table\", \"compatibility\", \"maps\", \"map_operations\", \"layout_encoding\", \"type_strings\", "
        "\"validation\"]},\n";
    indent(output, 1);
    output += "\"package\": {\"name\": ";
    json_string(output, module.package_name);
    output += ", \"version\": ";
    json_string(output, module.package_version);
    output += "},\n";
    indent(output, 1);
    output += "\"target\": {\"arch\": ";
    output += std::format("{}", module.arch);
    output += ", \"os\": ";
    output += std::format("{}", module.os);
    output += ", \"abi\": ";
    output += std::format("{}", module.target_abi);
    output += ", \"compiler\": ";
    output += std::format("{}", module.compiler);
    output += ", \"calling_convention\": ";
    output += std::format("{}", module.calling_convention);
    output += "},\n";
    const auto hashes = amc::hash_table(module);
    indent(output, 1);
    output +=
        "\"hash\": {\"algorithm\": 0, \"descriptor_version\": 1, "
        "\"canonical_version\": 1, \"flags\": 0, \"abi\": ";
    json_string(output, hash_hex(amc::abi_hash(module)));
    output += ", \"records\": [";
    for (size_t i = 0; i < hashes.size(); ++i) {
        if (i) output += ", ";
        output += "{\"kind\": ";
        output += std::format("{}", static_cast<uint32_t>(hashes[i].kind));
        output += ", \"target_kind\": ";
        output += std::format("{}", static_cast<uint32_t>(hashes[i].target_kind));
        output += ", \"target_index\": ";
        output += std::format("{}", hashes[i].target_index);
        output += ", \"flags\": ";
        output += std::format("{}", hashes[i].flags);
        output += ", \"value\": ";
        json_string(output, hash_hex(hashes[i].value));
        output += "}";
    }
    output += "]},\n";
    indent(output, 1);
    output +=
        "\"runtime_descriptor\": {\"type_id_bits\": 128, \"registry\": \"runtime::TypeRegistry\", "
        "\"type_count\": ";
    output += std::format("{}", module.types.size());
    output += ", \"function_count\": ";
    output += std::format("{}", module.functions.size());
    output += ", \"symbol_count\": ";
    output += std::format("{}", module.symbols.size());
    output += "},\n";
    indent(output, 1);
    output += "\"types\": [\n";
    for (size_t i = 0; i < module.types.size(); ++i) {
        const auto &type = module.types[i];
        indent(output, 2);
        output += "{\"name\": ";
        json_string(output, type.name);
        output += ", \"kind\": ";
        json_string(output, amc::type_kind_name(type.kind));
        output += ", \"id\": ";
        json_string(output, hash_hex(type.id));
        output += ", \"layout_hash\": ";
        json_string(output, hash_hex(type.layout_hash));
        output += ", \"size\": ";
        output += std::format("{}", type.size);
        output += ", \"align\": ";
        output += std::format("{}", type.align);
        output += ", \"flags\": ";
        output += std::format("{}", type.flags);
        output += ", \"field_begin\": ";
        output += std::format("{}", type.field_begin);
        output += ", \"field_count\": ";
        output += std::format("{}", type.field_count);
        output += ", \"array_count\": ";
        output += std::format("{}", type.array_count);
        output += ", \"primitive_abi\": ";
        if (type.kind == amc::TypeKind::PRIMITIVE)
            write_json_primitive_abi(type, output);
        else
            output += "null";
        output += ", \"string_encoding\": ";
        if (type.string_encoding == amc::string_encoding_absent)
            output += "null";
        else
            output += std::format("{}", type.string_encoding);
        output += "}";
        output += (i + 1 == module.types.size() ? "\n" : ",\n");
    }
    indent(output, 1);
    output += "],\n";
    indent(output, 1);
    output += "\"fields\": [\n";
    for (size_t i = 0; i < module.fields.size(); ++i) {
        const auto &field = module.fields[i];
        indent(output, 2);
        output += "{\"name\": ";
        json_string(output, field.name);
        output += ", \"owner_type\": ";
        json_string(output, hash_hex(field.owner_type));
        output += ", \"type_id\": ";
        json_string(output, hash_hex(field.type_id));
        output += ", \"offset\": ";
        output += std::format("{}", field.offset);
        output += ", \"flags\": ";
        output += std::format("{}", field.flags);
        output += "}";
        output += (i + 1 == module.fields.size() ? "\n" : ",\n");
    }
    indent(output, 1);
    output += "],\n";
    indent(output, 1);
    output += "\"functions\": [\n";
    for (size_t i = 0; i < module.functions.size(); ++i) {
        const auto &function = module.functions[i];
        indent(output, 2);
        output += "{\"name\": ";
        json_string(output, function.name);
        output += ", \"owner_type\": ";
        json_string(output, hash_hex(function.owner_type));
        output += ", \"signature\": ";
        json_string(output, hash_hex(function.signature));
        output += ", \"return_type\": ";
        json_string(output, hash_hex(function.return_type));
        output += ", \"calling_convention\": ";
        output += std::format("{}", function.calling_convention);
        output += ", \"flags\": ";
        output += std::format("{}", function.flags);
        output += ", \"parameters\": [";
        for (size_t p = 0; p < function.params.size(); ++p) {
            const auto &parameter = function.params[p];
            if (p) output += ", ";
            output += "{\"name\": ";
            json_string(output, parameter.name);
            output += ", \"type_id\": ";
            json_string(output, hash_hex(parameter.type_id));
            output += ", \"flags\": ";
            output += std::format("{}", parameter.flags);
            output += "}";
        }
        output += "]}";
        output += (i + 1 == module.functions.size() ? "\n" : ",\n");
    }
    indent(output, 1);
    output += "],\n";
    indent(output, 1);
    output += "\"symbols\": [\n";
    for (size_t i = 0; i < module.symbols.size(); ++i) {
        const auto &symbol = module.symbols[i];
        indent(output, 2);
        output += "{\"name\": ";
        json_string(output, symbol.name);
        output += ", \"kind\": ";
        json_string(output, symbol.kind == amc::SymbolKind::TYPE    ? "type"
                            : symbol.kind == amc::SymbolKind::FIELD ? "field"
                                                                    : "function");
        output += ", \"target_index\": ";
        output += std::format("{}", symbol.target_index);
        output += "}";
        output += (i + 1 == module.symbols.size() ? "\n" : ",\n");
    }
    indent(output, 1);
    output += "],\n";
    indent(output, 1);
    output += "\"compatibility\": [";
    for (size_t i = 0; i < module.compatibility.size(); ++i) {
        if (i) output += ", ";
        const auto &record = module.compatibility[i];
        output += "{\"kind\": ";
        json_string(output, amc::compatibility_name(record.kind));
        output += ", \"source_type\": ";
        json_string(output, hash_hex(record.source_type));
        output += ", \"target_type\": ";
        json_string(output, hash_hex(record.target_type));
        output += ", \"map_index\": ";
        output += std::format("{}", record.map_index);
        output += ", \"flags\": ";
        output += std::format("{}", record.flags);
        output += "}";
    }
    output += "],\n";
    indent(output, 1);
    output += "\"maps\": [";
    for (size_t i = 0; i < module.maps.size(); ++i) {
        if (i) output += ", ";
        const auto &map = module.maps[i];
        output += "{\"source\": ";
        json_string(output, map.source_name);
        output += ", \"target\": ";
        json_string(output, map.target_name);
        output += ", \"source_type\": ";
        json_string(output, hash_hex(map.source_type));
        output += ", \"target_type\": ";
        json_string(output, hash_hex(map.target_type));
        output += ", \"operation_begin\": ";
        output += std::format("{}", map.operation_begin);
        output += ", \"operation_count\": ";
        output += std::format("{}", map.operations.size());
        output += ", \"flags\": ";
        output += std::format("{}", map.flags);
        output += ", \"operations\": ";
        write_json_operations(map.operations, output);
        output += "}";
    }
    output += "]\n}\n";
}

}   // namespace skl::amc::dump
