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
#include "SKL/AMC/Backend/Wasm/CGuest.h"

#include "SKL/AMC/Backend/Wasm/Canonical.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <map>
#include <string_view>

#include <fmt/format.h>

namespace skl::amc::lang::wasm {
namespace {

const Type *find_type(const ABIModule &module, Hash128 id) {
    for (const auto &type : module.types)
        if (type.id == id) return &type;
    return nullptr;
}

bool is_c_keyword(std::string_view name) {
    static constexpr std::array<std::string_view, 44> keywords = {"auto", "break", "case", "char", "const", "continue",
        "default", "do", "double", "else", "enum", "extern", "float", "for", "goto", "if", "inline", "int", "long",
        "register", "restrict", "return", "short", "signed", "sizeof", "static", "struct", "switch", "typedef", "union",
        "unsigned", "void", "volatile", "while", "bool", "true", "false", "NULL", "alignas", "alignof", "static_assert",
        "thread_local", "typeof", "asm"};
    return std::find(keywords.begin(), keywords.end(), name) != keywords.end();
}

std::string c_ident(std::string_view name) {
    std::string result;
    result.reserve(name.size() + 1);
    for (const char c : name)
        result += (std::isalnum(static_cast<unsigned char>(c)) || c == '_') ? c : '_';
    if (result.empty()) result = "value";
    if (std::isdigit(static_cast<unsigned char>(result[0]))) result.insert(result.begin(), '_');
    if (is_c_keyword(result)) result += '_';
    return result;
}

struct Shape {
    CanonicalKind kind = CanonicalKind::UNSUPPORTED;
    Hash128 element{};
    std::string c_type;
    std::string element_name;
};

std::string record_name(const ABIModule &module, Hash128 id) {
    const Type *type = find_type(module, id);
    return type != nullptr ? c_ident(type->name) : std::string("Record");
}

std::string abi_type_symbol(const ABIModule &module, Hash128 id) { return record_name(module, id); }

std::string shape_symbol(const ABIModule &module, Hash128 id) {
    const Type *type = find_type(module, id);
    if (type == nullptr) return "value";
    return type->name == "abix_wasm_shared_span" ? "shared_span" : c_ident(type->name);
}

std::string scalar_name(CanonicalKind kind) {
    switch (kind) {
        case CanonicalKind::BOOL:   return "bool";
        case CanonicalKind::I32:
        case CanonicalKind::ENUM:   return "i32";
        case CanonicalKind::I64:    return "i64";
        case CanonicalKind::F32:    return "f32";
        case CanonicalKind::F64:    return "f64";
        case CanonicalKind::HANDLE: return "handle";
        default:                    return {};
    }
}

std::string scalar_c_type(CanonicalKind kind) {
    switch (kind) {
        case CanonicalKind::BOOL:   return "bool";
        case CanonicalKind::I32:
        case CanonicalKind::ENUM:   return "int32_t";
        case CanonicalKind::I64:    return "int64_t";
        case CanonicalKind::F32:    return "float";
        case CanonicalKind::F64:    return "double";
        case CanonicalKind::HANDLE: return "uint64_t";
        default:                    return {};
    }
}

std::string span_type_name(const ABIModule &module, Hash128 element) {
    const CanonicalType canonical = canonical_type(module, element);
    const std::string name = scalar_name(canonical.kind);
    if (!name.empty()) return "amc_wasm_span_" + name;
    if (canonical.kind == CanonicalKind::RECORD) return "amc_wasm_span_" + record_name(module, element);
    return {};
}

std::string span_element_c_type(const ABIModule &module, Hash128 element) {
    const CanonicalType canonical = canonical_type(module, element);
    const std::string name = scalar_c_type(canonical.kind);
    if (!name.empty()) return name;
    if (canonical.kind == CanonicalKind::RECORD) return "amc_wasm_" + record_name(module, element);
    return {};
}

Shape shape_of(const ABIModule &module, Hash128 id) {
    const CanonicalType canonical = canonical_type(module, id);
    Shape shape;
    shape.kind = canonical.kind;
    shape.element = canonical.element;
    switch (canonical.kind) {
        case CanonicalKind::VOID:   shape.c_type = "void"; break;
        case CanonicalKind::BOOL:
        case CanonicalKind::I32:
        case CanonicalKind::I64:
        case CanonicalKind::F32:
        case CanonicalKind::F64:
        case CanonicalKind::ENUM:
        case CanonicalKind::HANDLE: shape.c_type = scalar_c_type(canonical.kind); break;
        case CanonicalKind::STRING: shape.c_type = "amc_wasm_str"; break;
        case CanonicalKind::SPAN:
            shape.c_type = span_type_name(module, canonical.element);
            shape.element_name = scalar_name(canonical_type(module, canonical.element).kind);
            if (shape.element_name.empty()) shape.element_name = "record";
            break;
        case CanonicalKind::RECORD:
            shape.c_type = find_type(module, id) != nullptr && find_type(module, id)->name == "abix_wasm_shared_span"
                             ? "amc_wasm_shared_span"
                             : "amc_wasm_" + record_name(module, id);
            break;
        case CanonicalKind::ARRAY:
        case CanonicalKind::OPTIONAL: shape.c_type = "amc_wasm_" + shape_symbol(module, id); break;
        default:                      break;
    }
    return shape;
}

std::string put_function(const ABIModule &module, Hash128 id) {
    const Shape shape = shape_of(module, id);
    switch (shape.kind) {
        case CanonicalKind::BOOL:   return "amc_wasm_put_bool";
        case CanonicalKind::I32:
        case CanonicalKind::ENUM:   return "amc_wasm_put_i32";
        case CanonicalKind::I64:    return "amc_wasm_put_i64";
        case CanonicalKind::F32:    return "amc_wasm_put_f32";
        case CanonicalKind::F64:    return "amc_wasm_put_f64";
        case CanonicalKind::HANDLE: return "amc_wasm_put_u64";
        case CanonicalKind::STRING: return "amc_wasm_put_string";
        case CanonicalKind::SPAN:   return "amc_wasm_put_" + shape.c_type;
        case CanonicalKind::RECORD:
            return find_type(module, id) != nullptr && find_type(module, id)->name == "abix_wasm_shared_span"
                     ? "amc_wasm_put_shared_span"
                     : "amc_wasm_put_" + record_name(module, id);
        case CanonicalKind::ARRAY:
        case CanonicalKind::OPTIONAL: return "amc_wasm_put_" + shape_symbol(module, id);
        default:                      return {};
    }
}

std::string read_function(const ABIModule &module, Hash128 id) {
    const Shape shape = shape_of(module, id);
    switch (shape.kind) {
        case CanonicalKind::BOOL:   return "amc_wasm_read_bool";
        case CanonicalKind::I32:
        case CanonicalKind::ENUM:   return "amc_wasm_read_i32";
        case CanonicalKind::I64:    return "amc_wasm_read_i64";
        case CanonicalKind::F32:    return "amc_wasm_read_f32";
        case CanonicalKind::F64:    return "amc_wasm_read_f64";
        case CanonicalKind::HANDLE: return "amc_wasm_read_u64";
        case CanonicalKind::RECORD:
            return find_type(module, id) != nullptr && find_type(module, id)->name == "abix_wasm_shared_span"
                     ? "amc_wasm_read_shared_span"
                     : "amc_wasm_read_" + record_name(module, id);
        case CanonicalKind::ARRAY:
        case CanonicalKind::OPTIONAL: return "amc_wasm_read_" + shape_symbol(module, id);
        default:                      return {};
    }
}

void emit_put(const ABIModule &module, Hash128 id, const std::string &value, std::string &code) {
    const Shape shape = shape_of(module, id);
    switch (shape.kind) {
        case CanonicalKind::VOID:   break;
        case CanonicalKind::STRING: code += fmt::format("    amc_wasm_put_string(&writer, {});\n", value); break;
        case CanonicalKind::SPAN:
            code += fmt::format("    amc_wasm_put_{}(&writer, {});\n", shape.c_type, value);
            break;
        case CanonicalKind::RECORD:
            if (find_type(module, id) != nullptr && find_type(module, id)->name == "abix_wasm_shared_span")
                code += fmt::format("    amc_wasm_put_shared_span(&writer, {});\n", value);
            else
                code += fmt::format("    amc_wasm_put_{}(&writer, &{});\n", record_name(module, id), value);
            break;
        case CanonicalKind::ARRAY:
        case CanonicalKind::OPTIONAL:
            code += fmt::format("    amc_wasm_put_{}(&writer, &{});\n", shape_symbol(module, id), value);
            break;
        default: code += fmt::format("    {}(&writer, {});\n", put_function(module, id), value); break;
    }
}

void emit_read(const ABIModule &module, Hash128 id, const std::string &out, std::string &code) {
    const Shape shape = shape_of(module, id);
    switch (shape.kind) {
        case CanonicalKind::RECORD:
            if (find_type(module, id) != nullptr && find_type(module, id)->name == "abix_wasm_shared_span")
                code += fmt::format("    amc_wasm_read_shared_span(&reader, {});\n", out);
            else
                code += fmt::format("    amc_wasm_read_{}(&reader, {});\n", record_name(module, id), out);
            break;
        case CanonicalKind::ARRAY:
        case CanonicalKind::OPTIONAL:
            code += fmt::format("    amc_wasm_read_{}(&reader, {});\n", shape_symbol(module, id), out);
            break;
        case CanonicalKind::STRING:
        case CanonicalKind::SPAN:   code += "    /* v1 rejects borrowed string/span returns. */\n"; break;
        default: code += fmt::format("    {} = {}(&reader);\n", out, read_function(module, id)); break;
    }
}

std::map<std::string, std::string> collect_spans(const ABIModule &module, const WasmContract &contract) {
    std::map<std::string, std::string> spans;
    for (const WasmFunction &function : contract.functions) {
        for (const Hash128 parameter : function.parameters) {
            const Shape shape = shape_of(module, parameter);
            if (shape.kind != CanonicalKind::SPAN) continue;
            spans.emplace(shape.c_type, span_element_c_type(module, shape.element));
        }
    }
    return spans;
}

bool has_value_return(const ABIModule &module, const WasmFunction &function) {
    return !(function.return_type == Hash128{}) && shape_of(module, function.return_type).kind != CanonicalKind::VOID;
}

void emit_header(
    const ABIModule &module, const WasmContract &contract, const CGuestOptions &options, std::string &code) {
    code += "/* Generated by AMC. Do not edit. */\n";
    code += "#ifndef AMC_WASM_GUEST_H\n#define AMC_WASM_GUEST_H\n\n";
    code += "#include <stdbool.h>\n#include <stddef.h>\n#include <stdint.h>\n\n";
    code += "#ifdef __cplusplus\nextern \"C\" {\n#endif\n\n";
    code += fmt::format("#define AMC_WASM_CONTRACT_ID \"{}\"\n", hash128_contract_string(contract.contract_id));
    code += fmt::format("#define AMC_WASM_PROFILE_VERSION {}u\n", contract.profile_version);
    code += fmt::format("#define AMC_WASM_CONTRACT_VERSION {}u\n", contract.contract_version);
    code += fmt::format("#define AMC_WASM_FEATURES_MASK {}u\n", wasm_features_mask(contract.features));
    code += fmt::format("#define AMC_WASM_GUEST_POINTER_BITS {}u\n", contract.guest_pointer_bits);
    code += "#define AMC_WASM_FEATURES \"";
    for (size_t i = 0; i < contract.features.size(); ++i) {
        if (i != 0) code += ",";
        code += contract.features[i];
    }
    code += "\"\n\n";
    code += fmt::format(
        "#ifndef AMC_WASM_BUFFER_SIZE\n#define AMC_WASM_BUFFER_SIZE ({}u)\n#endif\n\n", options.buffer_size);

    code += R"C(typedef struct amc_wasm_error {
    uint64_t domain;
    int32_t value;
    uint32_t reserved;
} amc_wasm_error;

typedef struct amc_wasm_status {
    int32_t code;
    uint32_t out_len;
    amc_wasm_error error;
} amc_wasm_status;

typedef struct amc_wasm_str {
    const uint8_t *data;
    uint32_t len;
} amc_wasm_str;

#define AMC_WASM_SHARED_SPAN_FLAG_SHARED 1u

typedef struct amc_wasm_shared_span {
    uint32_t offset;
    uint32_t len;
    uint32_t flags;
    uint32_t generation;
} amc_wasm_shared_span;

typedef struct amc_wasm_async_token {
    uint64_t id;
    uint32_t flags;
    uint32_t reserved;
} amc_wasm_async_token;

typedef struct amc_wasm_async_completion {
    amc_wasm_async_token token;
    uint32_t state;
    uint32_t status;
    uint32_t payload_offset;
    uint32_t payload_len;
} amc_wasm_async_completion;

typedef struct amc_wasm_event_ex {
    uint32_t event_id;
    uint32_t flags;
    uint64_t task_id;
    uint32_t state;
    uint32_t timeout_ms;
    uint32_t payload_offset;
    uint32_t payload_len;
} amc_wasm_event_ex;

)C";

    for (const auto &span : collect_spans(module, contract)) {
        code += fmt::format("typedef struct {} {{\n    const {} *data;\n    uint32_t len;\n}} {};\n\n", span.first,
            span.second, span.first);
    }

    for (const WasmType &type : contract.types) {
        const Type *abi_type = find_type(module, type.type_id);
        if (abi_type == nullptr || abi_type->name == "abix_wasm_shared_span") continue;
        const std::string symbol = shape_symbol(module, type.type_id);
        if (type.kind == WasmTypeKind::ARRAY) {
            const Shape element = shape_of(module, type.element_type);
            code += fmt::format("typedef struct amc_wasm_{} {{\n", symbol);
            code += fmt::format("    {} data[{}];\n", element.c_type, type.element_count);
            code += fmt::format("}} amc_wasm_{};\n\n", symbol);
            continue;
        }
        if (type.kind == WasmTypeKind::OPTIONAL) {
            const Shape element = shape_of(module, type.element_type);
            code += fmt::format("typedef struct amc_wasm_{} {{\n", symbol);
            code += "    uint32_t discriminant;\n    uint32_t reserved;\n";
            code += fmt::format("    {} value;\n", element.c_type);
            code += fmt::format("}} amc_wasm_{};\n\n", symbol);
            continue;
        }
        code += fmt::format("typedef struct amc_wasm_{} {{\n", symbol);
        for (const WasmField &field : type.fields) {
            const Shape shape = shape_of(module, field.type_id);
            if (shape.c_type.empty()) continue;
            code += fmt::format("    {} {};\n", shape.c_type, c_ident(field.name));
        }
        code += fmt::format("}} amc_wasm_{};\n\n", symbol);
    }

    for (uint32_t index = 0; index < contract.functions.size(); ++index) {
        const WasmFunction &function = contract.functions[index];
        const std::string name = c_ident(function.name);
        std::string parameters;
        for (size_t i = 0; i < function.parameters.size(); ++i) {
            if (i != 0) parameters += ", ";
            parameters += fmt::format("{} arg{}", shape_of(module, function.parameters[i]).c_type, i);
        }
        std::string out;
        if (has_value_return(module, function)) {
            const Shape shape = shape_of(module, function.return_type);
            if (shape.kind == CanonicalKind::STRING || shape.kind == CanonicalKind::SPAN) {
                out = ", void *out";
            } else {
                out = fmt::format(", {} *out", shape.c_type);
            }
        }
        if (parameters.empty() && out.empty())
            parameters = "void";
        else if (parameters.empty())
            parameters = out.substr(2);
        else
            parameters += out;
        code += fmt::format("amc_wasm_status {}({});\n", name, parameters);
    }
    code += "\namc_wasm_status amc_wasm_release_handle(uint64_t handle);\n";
    code += "int32_t amc_wasm_has_capability(const char *name, uint32_t len);\n";
    code += "int32_t on_event(uint32_t event_id, uint32_t payload_ptr, uint32_t payload_len);\n";
    code += "int32_t abix_wasm_on_event_ex(uint32_t event_ptr);\n";
    code += "int32_t abix_wasm_on_async(uint32_t completion_ptr);\n";
    code += "int32_t abix_wasm_on_cancel(uint64_t task_id);\n\n";
    code += "#ifdef __cplusplus\n}\n#endif\n\n#endif /* AMC_WASM_GUEST_H */\n";
}

void emit_record_codec(const ABIModule &module, const WasmType &type, std::string &code) {
    const Type *abi_type = find_type(module, type.type_id);
    if (abi_type == nullptr || abi_type->name == "abix_wasm_shared_span") return;
    const std::string name = c_ident(abi_type->name);
    code += fmt::format(
        "static inline void amc_wasm_put_{}(amc_wasm_writer *writer, const amc_wasm_{} *value) {{\n", name, name);
    for (const WasmField &field : type.fields) {
        const Shape shape = shape_of(module, field.type_id);
        switch (shape.kind) {
            case CanonicalKind::STRING:
            case CanonicalKind::SPAN:   break;
            case CanonicalKind::RECORD:
                code += fmt::format("    amc_wasm_put_{}(writer, &value->{});\n", record_name(module, field.type_id),
                    c_ident(field.name));
                break;
            case CanonicalKind::ARRAY:
            case CanonicalKind::OPTIONAL:
                code += fmt::format("    amc_wasm_put_{}(writer, &value->{});\n", shape_symbol(module, field.type_id),
                    c_ident(field.name));
                break;
            default:
                code += fmt::format(
                    "    {}(writer, value->{});\n", put_function(module, field.type_id), c_ident(field.name));
                break;
        }
    }
    code += "}\n\n";

    code +=
        fmt::format("static inline void amc_wasm_read_{}(amc_wasm_reader *reader, amc_wasm_{} *out) {{\n", name, name);
    for (const WasmField &field : type.fields) {
        const Shape shape = shape_of(module, field.type_id);
        switch (shape.kind) {
            case CanonicalKind::RECORD:
                code += fmt::format("    amc_wasm_read_{}(reader, &out->{});\n", record_name(module, field.type_id),
                    c_ident(field.name));
                break;
            case CanonicalKind::ARRAY:
            case CanonicalKind::OPTIONAL:
                code += fmt::format("    amc_wasm_read_{}(reader, &out->{});\n", shape_symbol(module, field.type_id),
                    c_ident(field.name));
                break;
            case CanonicalKind::STRING:
            case CanonicalKind::SPAN:   break;
            default:
                code += fmt::format(
                    "    out->{} = {}(reader);\n", c_ident(field.name), read_function(module, field.type_id));
                break;
        }
    }
    code += "}\n\n";
}

void emit_function(const ABIModule &module, const WasmFunction &function, uint32_t function_id, std::string &code) {
    const std::string name = c_ident(function.name);
    std::string parameters;
    for (size_t i = 0; i < function.parameters.size(); ++i) {
        if (i != 0) parameters += ", ";
        parameters += fmt::format("{} arg{}", shape_of(module, function.parameters[i]).c_type, i);
    }
    const bool has_return = has_value_return(module, function);
    std::string out;
    if (has_return) {
        const Shape shape = shape_of(module, function.return_type);
        if (shape.kind == CanonicalKind::STRING || shape.kind == CanonicalKind::SPAN)
            out = ", void *out";
        else
            out = fmt::format(", {} *out", shape.c_type);
    }
    if (parameters.empty() && out.empty())
        parameters = "void";
    else if (parameters.empty())
        parameters = out.substr(2);
    else
        parameters += out;

    code += fmt::format("\namc_wasm_status {}({}) {{\n", name, parameters);
    code += "    amc_wasm_writer writer;\n";
    code += "    amc_wasm_writer_init(&writer, amc_wasm_input, AMC_WASM_BUFFER_SIZE);\n";
    for (size_t i = 0; i < function.parameters.size(); ++i)
        emit_put(module, function.parameters[i], fmt::format("arg{}", i), code);
    code += "    if (writer.failed) return amc_wasm_local_error(-1);\n";
    code += fmt::format("    amc_wasm_status status = amc_wasm_invoke({}u, writer.len);\n", function_id);
    code += "    if (status.code != 0) return status;\n";
    if (has_return) {
        const Shape shape = shape_of(module, function.return_type);
        if (shape.kind == CanonicalKind::STRING || shape.kind == CanonicalKind::SPAN) {
            code += "    (void)out;\n";
        } else {
            code += "    amc_wasm_reader reader;\n";
            code += "    amc_wasm_reader_init(&reader, amc_wasm_output, status.out_len);\n";
            const Shape return_shape = shape_of(module, function.return_type);
            emit_read(module, function.return_type, return_shape.kind == CanonicalKind::RECORD ? "out" : "*out", code);
            code += "    if (reader.failed) return amc_wasm_local_error(-2);\n";
        }
    }
    code += "    return status;\n}\n";
}

std::string emit_element_put(const ABIModule &module, Hash128 id, const std::string &value) {
    const Shape shape = shape_of(module, id);
    if (shape.kind == CanonicalKind::RECORD)
        return fmt::format("amc_wasm_put_{}(writer, &{});", record_name(module, id), value);
    return fmt::format("{}(writer, {});", put_function(module, id), value);
}

std::string emit_element_read(const ABIModule &module, Hash128 id, const std::string &out) {
    const Shape shape = shape_of(module, id);
    if (shape.kind == CanonicalKind::RECORD)
        return fmt::format("amc_wasm_read_{}(reader, &{});", record_name(module, id), out);
    return fmt::format("{} = {}(reader);", out, read_function(module, id));
}

void emit_array_codec(const ABIModule &module, const WasmType &type, std::string &code) {
    const std::string symbol = shape_symbol(module, type.type_id);
    code += fmt::format(
        "static inline void amc_wasm_put_{}(amc_wasm_writer *writer, const amc_wasm_{} *value) {{\n", symbol, symbol);
    code += fmt::format("    for (uint32_t i = 0; i < {}; ++i) {{\n", type.element_count);
    code += "        " + emit_element_put(module, type.element_type, "value->data[i]") + "\n";
    code += "    }\n}\n\n";
    code += fmt::format(
        "static inline void amc_wasm_read_{}(amc_wasm_reader *reader, amc_wasm_{} *out) {{\n", symbol, symbol);
    code += fmt::format("    for (uint32_t i = 0; i < {}; ++i) {{\n", type.element_count);
    code += "        " + emit_element_read(module, type.element_type, "out->data[i]") + "\n";
    code += "    }\n}\n\n";
}

void emit_optional_codec(const ABIModule &module, const WasmType &type, std::string &code) {
    const std::string symbol = shape_symbol(module, type.type_id);
    const Shape element = shape_of(module, type.element_type);
    const uint32_t element_size = canonical_type(module, type.element_type).size;
    code += fmt::format(
        "static inline void amc_wasm_put_{}(amc_wasm_writer *writer, const amc_wasm_{} *value) {{\n", symbol, symbol);
    code += "    amc_wasm_put_u32(writer, value->discriminant);\n";
    code += "    amc_wasm_put_u32(writer, value->reserved);\n";
    code += "    if (value->discriminant == 1) {\n";
    code += "        " + emit_element_put(module, type.element_type, "value->value") + "\n";
    code += "    } else if (value->discriminant == 0) {\n";
    code += fmt::format("        amc_wasm_put_zeros(writer, {});\n", element_size);
    code += "    } else {\n        writer->failed = 1;\n    }\n}\n\n";
    code += fmt::format(
        "static inline void amc_wasm_read_{}(amc_wasm_reader *reader, amc_wasm_{} *out) {{\n", symbol, symbol);
    code += "    out->discriminant = amc_wasm_read_u32(reader);\n";
    code += "    out->reserved = amc_wasm_read_u32(reader);\n";
    code += "    if (out->reserved != 0) {\n        reader->failed = 1;\n        return;\n    }\n";
    code += "    if (out->discriminant == 0) {\n";
    code += fmt::format("        amc_wasm_reader_skip(reader, {});\n", element_size);
    if (element.kind == CanonicalKind::RECORD)
        code += fmt::format("        out->value = (amc_wasm_{}){{0}};\n", record_name(module, type.element_type));
    else
        code += "        out->value = 0;\n";
    code += "        return;\n    }\n";
    code += "    if (out->discriminant != 1) {\n        reader->failed = 1;\n        return;\n    }\n";
    code += "    " + emit_element_read(module, type.element_type, "out->value") + "\n";
    code += "}\n\n";
}

void emit_source(
    const ABIModule &module, const WasmContract &contract, const CGuestOptions &options, std::string &code) {
    code += "/* Generated by AMC. Do not edit. */\n";
    code += "#include \"amc_wasm.h\"\n\n";
    code += "#if defined(__wasm__)\n";
    code += "#define AMC_WASM_IMPORT(name) __attribute__((import_module(\"env\"), import_name(name)))\n";
    code += "#else\n#define AMC_WASM_IMPORT(name)\n#endif\n\n";
    code +=
        "AMC_WASM_IMPORT(\"amc_wasm_call\") extern int32_t amc_wasm_call(uint32_t func_id, uint32_t in_ptr, "
        "uint32_t in_len, uint32_t out_ptr, uint32_t out_cap, uint32_t out_len_ptr, uint32_t err_ptr);\n";
    code += "AMC_WASM_IMPORT(\"amc_wasm_release\") extern int32_t amc_wasm_release(uint64_t handle);\n";
    code +=
        "AMC_WASM_IMPORT(\"amc_wasm_capability\") extern int32_t amc_wasm_capability(uint32_t name_ptr, "
        "uint32_t name_len);\n\n";
    code += "static uint8_t amc_wasm_input[AMC_WASM_BUFFER_SIZE];\n";
    code += "static uint8_t amc_wasm_output[AMC_WASM_BUFFER_SIZE];\n\n";

    code += R"C(typedef struct amc_wasm_writer {
    uint8_t *data;
    uint32_t cap;
    uint32_t len;
    int32_t failed;
} amc_wasm_writer;

typedef struct amc_wasm_reader {
    const uint8_t *data;
    uint32_t len;
    uint32_t pos;
    int32_t failed;
} amc_wasm_reader;

static inline void amc_wasm_writer_init(amc_wasm_writer *writer, uint8_t *data, uint32_t cap) {
    writer->data = data;
    writer->cap = cap;
    writer->len = 0;
    writer->failed = 0;
}

static inline void amc_wasm_reader_init(amc_wasm_reader *reader, const uint8_t *data, uint32_t len) {
    reader->data = data;
    reader->len = len;
    reader->pos = 0;
    reader->failed = 0;
}

static inline void amc_wasm_put_bytes(amc_wasm_writer *writer, const uint8_t *data, uint32_t len) {
    if (writer->failed || len > writer->cap - writer->len) {
        writer->failed = 1;
        return;
    }
    for (uint32_t i = 0; i < len; ++i) writer->data[writer->len + i] = data[i];
    writer->len += len;
}

static inline void amc_wasm_put_u32(amc_wasm_writer *writer, uint32_t value) {
    if (writer->failed || writer->len + 4u > writer->cap) {
        writer->failed = 1;
        return;
    }
    for (int shift = 0; shift < 32; shift += 8)
        writer->data[writer->len++] = (uint8_t)((value >> shift) & 0xFFu);
}

static inline void amc_wasm_put_i32(amc_wasm_writer *writer, int32_t value) {
    amc_wasm_put_u32(writer, (uint32_t)value);
}

static inline void amc_wasm_put_u64(amc_wasm_writer *writer, uint64_t value) {
    amc_wasm_put_u32(writer, (uint32_t)(value & 0xFFFFFFFFu));
    amc_wasm_put_u32(writer, (uint32_t)(value >> 32));
}

static inline void amc_wasm_put_i64(amc_wasm_writer *writer, int64_t value) {
    amc_wasm_put_u64(writer, (uint64_t)value);
}

static inline void amc_wasm_put_f32(amc_wasm_writer *writer, float value) {
    union { float f; uint32_t u; } bits;
    bits.f = value;
    amc_wasm_put_u32(writer, bits.u);
}

static inline void amc_wasm_put_f64(amc_wasm_writer *writer, double value) {
    union { double f; uint64_t u; } bits;
    bits.f = value;
    amc_wasm_put_u64(writer, bits.u);
}

static inline void amc_wasm_put_bool(amc_wasm_writer *writer, bool value) {
    amc_wasm_put_i32(writer, value ? 1 : 0);
}

static inline void amc_wasm_put_string(amc_wasm_writer *writer, amc_wasm_str value) {
    const uint32_t offset = value.len == 0 ? 0u : writer->len;
    amc_wasm_put_u32(writer, offset);
    amc_wasm_put_u32(writer, value.len);
    amc_wasm_put_u32(writer, 0u);
    amc_wasm_put_u32(writer, 0u);
    if (value.len != 0) amc_wasm_put_bytes(writer, value.data, value.len);
}

static inline void amc_wasm_put_shared_span(amc_wasm_writer *writer, amc_wasm_shared_span value) {
    amc_wasm_put_u32(writer, value.offset);
    amc_wasm_put_u32(writer, value.len);
    amc_wasm_put_u32(writer, value.flags);
    amc_wasm_put_u32(writer, value.generation);
}

static inline const uint8_t *amc_wasm_take(amc_wasm_reader *reader, uint32_t len) {
    if (reader->failed || len > reader->len - reader->pos) {
        reader->failed = 1;
        return 0;
    }
    const uint8_t *data = reader->data + reader->pos;
    reader->pos += len;
    return data;
}

static inline uint32_t amc_wasm_read_u32(amc_wasm_reader *reader) {
    const uint8_t *data = amc_wasm_take(reader, 4u);
    if (data == 0) return 0;
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) | ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
}

static inline int32_t amc_wasm_read_i32(amc_wasm_reader *reader) {
    return (int32_t)amc_wasm_read_u32(reader);
}

static inline uint64_t amc_wasm_read_u64(amc_wasm_reader *reader) {
    const uint64_t lo = amc_wasm_read_u32(reader);
    const uint64_t hi = amc_wasm_read_u32(reader);
    return lo | (hi << 32);
}

static inline int64_t amc_wasm_read_i64(amc_wasm_reader *reader) {
    return (int64_t)amc_wasm_read_u64(reader);
}

static inline float amc_wasm_read_f32(amc_wasm_reader *reader) {
    union { float f; uint32_t u; } bits;
    bits.u = amc_wasm_read_u32(reader);
    return bits.f;
}

static inline double amc_wasm_read_f64(amc_wasm_reader *reader) {
    union { double f; uint64_t u; } bits;
    bits.u = amc_wasm_read_u64(reader);
    return bits.f;
}

static inline bool amc_wasm_read_bool(amc_wasm_reader *reader) {
    return amc_wasm_read_i32(reader) != 0;
}

static inline void amc_wasm_read_shared_span(amc_wasm_reader *reader, amc_wasm_shared_span *out) {
    out->offset = amc_wasm_read_u32(reader);
    out->len = amc_wasm_read_u32(reader);
    out->flags = amc_wasm_read_u32(reader);
    out->generation = amc_wasm_read_u32(reader);
}

static inline amc_wasm_status amc_wasm_local_error(int32_t code) {
    amc_wasm_status status;
    status.code = code;
    status.out_len = 0;
    status.error.domain = 0;
    status.error.value = code;
    status.error.reserved = 0;
    return status;
}

static inline void amc_wasm_put_zeros(amc_wasm_writer *writer, uint32_t len) {
    if (writer->failed || len > writer->cap - writer->len) {
        writer->failed = 1;
        return;
    }
    for (uint32_t i = 0; i < len; ++i) writer->data[writer->len + i] = 0;
    writer->len += len;
}

static inline void amc_wasm_reader_skip(amc_wasm_reader *reader, uint32_t len) {
    (void)amc_wasm_take(reader, len);
}

static inline amc_wasm_status amc_wasm_invoke(uint32_t func_id, uint32_t in_len) {
    uint32_t out_len = 0;
    amc_wasm_error error;
    error.domain = 0;
    error.value = 0;
    error.reserved = 0;
    amc_wasm_status status;
    status.code = amc_wasm_call(func_id, (uint32_t)(uintptr_t)amc_wasm_input, in_len,
        (uint32_t)(uintptr_t)amc_wasm_output, AMC_WASM_BUFFER_SIZE, (uint32_t)(uintptr_t)&out_len,
        (uint32_t)(uintptr_t)&error);
    status.out_len = out_len;
    status.error = error;
    return status;
}

)C";

    for (const auto &span : collect_spans(module, contract)) {
        const std::string &name = span.first;
        const std::string &element = span.second;
        code += fmt::format("static inline void amc_wasm_put_{}(amc_wasm_writer *writer, {} value) {{\n", name, name);
        code += "    const uint32_t offset = value.len == 0 ? 0u : writer->len;\n";
        code += "    amc_wasm_put_u32(writer, offset);\n";
        code += "    amc_wasm_put_u32(writer, value.len);\n";
        code += "    for (uint32_t i = 0; i < value.len; ++i) {\n";
        if (element.rfind("amc_wasm_", 0) == 0 && element != "amc_wasm_str") {
            const std::string record = element.substr(std::string("amc_wasm_").size());
            code += fmt::format("        amc_wasm_put_{}(writer, &value.data[i]);\n", record);
        } else {
            code += fmt::format("        {}(writer, value.data[i]);\n", element == "bool"      ? "amc_wasm_put_bool"
                                                                        : element == "int32_t" ? "amc_wasm_put_i32"
                                                                        : element == "int64_t" ? "amc_wasm_put_i64"
                                                                        : element == "float"   ? "amc_wasm_put_f32"
                                                                        : element == "double"  ? "amc_wasm_put_f64"
                                                                                               : "amc_wasm_put_u64");
        }
        code += "    }\n}\n\n";
    }

    // Forward declarations keep the codecs independent of declaration order.
    for (const WasmType &type : contract.types) {
        const Type *abi_type = find_type(module, type.type_id);
        if (abi_type == nullptr || abi_type->name == "abix_wasm_shared_span") continue;
        const std::string symbol = shape_symbol(module, type.type_id);
        code += fmt::format(
            "static inline void amc_wasm_put_{}(amc_wasm_writer *writer, const amc_wasm_{} *value);\n", symbol, symbol);
        code += fmt::format(
            "static inline void amc_wasm_read_{}(amc_wasm_reader *reader, amc_wasm_{} *out);\n", symbol, symbol);
    }
    code += "\n";
    for (const WasmType &type : contract.types) {
        if (type.kind == WasmTypeKind::ARRAY)
            emit_array_codec(module, type, code);
        else if (type.kind == WasmTypeKind::OPTIONAL)
            emit_optional_codec(module, type, code);
    }
    for (const WasmType &type : contract.types) {
        if (type.kind == WasmTypeKind::RECORD) emit_record_codec(module, type, code);
    }

    for (uint32_t index = 0; index < contract.functions.size(); ++index)
        emit_function(module, contract.functions[index], index, code);

    code += R"C(
amc_wasm_status amc_wasm_release_handle(uint64_t handle) {
    amc_wasm_status status;
    status.code = amc_wasm_release(handle);
    status.out_len = 0;
    status.error.domain = 0;
    status.error.value = status.code;
    status.error.reserved = 0;
    return status;
}

int32_t amc_wasm_has_capability(const char *name, uint32_t len) {
    if (name == NULL || len == 0) return 0;
    return amc_wasm_capability((uint32_t)(uintptr_t)name, len) == 0 ? 1 : 0;
}

#if defined(__wasm__)
__attribute__((weak))
#endif
int32_t on_event(uint32_t event_id, uint32_t payload_ptr, uint32_t payload_len) {
    (void)event_id;
    (void)payload_ptr;
    (void)payload_len;
    return 0;
}

#if defined(__wasm__)
__attribute__((weak))
#endif
int32_t abix_wasm_on_event_ex(uint32_t event_ptr) {
    (void)event_ptr;
    return 0;
}

#if defined(__wasm__)
__attribute__((weak))
#endif
int32_t abix_wasm_on_async(uint32_t completion_ptr) {
    (void)completion_ptr;
    return 0;
}

#if defined(__wasm__)
__attribute__((weak))
#endif
int32_t abix_wasm_on_cancel(uint64_t task_id) {
    (void)task_id;
    return 0;
}
)C";
}

}   // namespace

bool generate_c_guest(const ABIModule &module, const WasmContract &contract, const CGuestOptions &options,
    CGuestFiles &files, std::string &error) {
    error.clear();
    files.header.clear();
    files.source.clear();
    for (const WasmFunction &function : contract.functions) {
        for (const Hash128 parameter : function.parameters) {
            const Shape shape = shape_of(module, parameter);
            if (shape.c_type.empty()) {
                error = fmt::format("C guest generator: parameter type of '{}' is not WASM-safe", function.name);
                return false;
            }
        }
        if (!(function.return_type == Hash128{})) {
            const Shape shape = shape_of(module, function.return_type);
            if (shape.kind == CanonicalKind::VOID) continue;
            if (shape.c_type.empty()) {
                error = fmt::format("C guest generator: return type of '{}' is not WASM-safe", function.name);
                return false;
            }
            if (shape.kind == CanonicalKind::STRING || shape.kind == CanonicalKind::SPAN) {
                error = fmt::format("C guest generator: '{}' returns a borrowed view, which v1 rejects", function.name);
                return false;
            }
        }
    }
    emit_header(module, contract, options, files.header);
    emit_source(module, contract, options, files.source);
    return true;
}

}   // namespace skl::amc::lang::wasm
