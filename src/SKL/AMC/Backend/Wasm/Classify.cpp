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
#include "SKL/AMC/Backend/Wasm/Classify.h"

#include "SKL/AMC/Backend/Wasm/Canonical.h"

#include <algorithm>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <fmt/format.h>

namespace skl::amc::lang::wasm {

namespace {

using diagnostics::Diagnostic;
using diagnostics::Severity;

std::string hash_string(Hash128 value) { return fmt::format("0x{:016x}:0x{:016x}", value.lo, value.hi); }

bool is_scalar_kind(CanonicalKind kind) {
    switch (kind) {
        case CanonicalKind::BOOL:
        case CanonicalKind::I32:
        case CanonicalKind::I64:
        case CanonicalKind::F32:
        case CanonicalKind::F64:
        case CanonicalKind::ENUM: return true;
        default:                  return false;
    }
}

const Type *find_type(const ABIModule &module, Hash128 id) {
    for (const auto &type : module.types)
        if (type.id == id) return &type;
    return nullptr;
}

const Field *find_field(const ABIModule &module, const Type &type, std::string_view name) {
    for (uint32_t i = 0; i < type.field_count; ++i) {
        const Field &field = module.fields[type.field_begin + i];
        if (field.name == name) return &field;
    }
    return nullptr;
}

bool is_optional_type(const Type &type) {
    return type.kind == TypeKind::RECORD
        && (type.name.rfind("abix_optional_", 0) == 0 || type.name.find("abix_optional<") != std::string::npos);
}

bool is_aggregate_kind(CanonicalKind kind) {
    return kind == CanonicalKind::RECORD || kind == CanonicalKind::ARRAY || kind == CanonicalKind::OPTIONAL;
}

Hash128 function_signature(const Function &function) {
    return function.signature == Hash128{} ? signature_hash(function) : function.signature;
}

Hash128 method_signature(const InterfaceMethod &method) {
    return method.signature == Hash128{} ? method_signature_hash(method) : method.signature;
}

enum class ValuePosition {
    PARAMETER,
    RETURN,
    FIELD,
};

struct Analysis {
    CanonicalType canonical;
    const char *code = nullptr;
    Hash128 source{};
    std::string message;

    bool ok() const { return code == nullptr; }
};

class Analyzer {
public:
    Analyzer(const ABIModule &module, const ClassifyOptions &options, WasmContract &contract,
        diagnostics::DiagnosticList &diagnostics)
        : m_module(module)
        , m_options(options)
        , m_contract(contract)
        , m_diagnostics(diagnostics) {}

    bool run();

private:
    bool classify_function(const Function &function);
    void classify_interfaces();
    void collect_interface_signatures();
    Analysis analyze(Hash128 type_id, ValuePosition position);
    Analysis analyze_record(const Type &type);
    Analysis analyze_optional(const Type &type);
    void add_shape_type(const Type &type, const CanonicalType &canonical);
    void add_type(WasmType type);
    bool is_interface_method_function(const Function &function) const;
    bool is_pointer_receiver(const Function &function) const;
    Hash128 function_source(const Function &function) const;
    Hash128 method_source(const InterfaceMethod &method) const;
    const SourceOrigin *source_origin(Hash128 type_id) const;
    void report(const Analysis &analysis, Hash128 fallback);
    void add_diagnostic(
        const char *code, Severity severity, std::string message, Hash128 source, Hash128 fallback = {});

    const ABIModule &m_module;
    const ClassifyOptions &m_options;
    WasmContract &m_contract;
    diagnostics::DiagnosticList &m_diagnostics;
    std::set<std::string> m_function_names;
    std::vector<Hash128> m_interface_signatures;
};

bool Analyzer::run() {
    if (m_module.pointer_bits != 0 && m_module.pointer_bits != 64) {
        add_diagnostic("wasm.unsupported.pointer_bits", Severity::ERROR,
            fmt::format("target.pointer_bits is {}; ABIX WASM requires a 64-bit host target", m_module.pointer_bits),
            {});
        return false;
    }
    if (m_module.pointer_bits == 0) {
        // Old artifacts predate the optional PLATFORM section. AMC only models
        // 64-bit ABIX targets, so treat an unrecorded width as 64 and surface
        // the missing fact instead of rejecting the canonical fixture.
        add_diagnostic("wasm.target.pointer_bits_unknown", Severity::WARNING,
            "target.pointer_bits is not recorded; treating the artifact as a 64-bit ABIX target", {});
    }

    collect_interface_signatures();

    if (!m_module.symbols.empty()) {
        for (const Symbol &symbol : m_module.symbols) {
            if (symbol.kind == SymbolKind::TYPE) {
                if (symbol.target_index >= m_module.types.size()) continue;
                const Type &type = m_module.types[symbol.target_index];
                // The symbol table also lists component types (primitive,
                // pointer, array) reachable from a signature. They are not
                // standalone exported values; the function/interface signature
                // check rejects an unsafe use. Only value-shaped type symbols
                // are classified here.
                const bool value_type = type.kind == TypeKind::RECORD
                                     || type.kind == TypeKind::ENUM
                                     || (type.flags & type_opaque) != 0
                                     || is_string_view(type)
                                     || is_span_view(type);
                if (!value_type) continue;
                const Analysis analysis = analyze(type.id, ValuePosition::PARAMETER);
                if (!analysis.ok()) report(analysis, type.id);
            } else if (symbol.kind == SymbolKind::FUNC) {
                if (symbol.target_index >= m_module.functions.size()) continue;
                const Function &function = m_module.functions[symbol.target_index];
                if (is_interface_method_function(function)
                    && ((function.flags & function_has_this) != 0 || is_pointer_receiver(function)))
                    continue;
                classify_function(function);
            }
        }
    } else {
        for (const Function &function : m_module.functions) {
            if ((function.flags & function_has_this) != 0) continue;
            classify_function(function);
        }
    }

    classify_interfaces();
    return !diagnostics::has_errors(m_diagnostics);
}

bool Analyzer::classify_function(const Function &function) {
    const Hash128 source = function_source(function);
    const auto fail = [&](const Analysis &analysis) {
        report(analysis, source);
        return false;
    };

    if ((function.flags & function_variadic) != 0)
        return fail(Analysis{{}, "wasm.unsupported.variadic", function.owner_type,
            fmt::format("function '{}' is variadic", function.name)});
    if ((function.flags & function_has_this) != 0)
        return fail(Analysis{{}, "wasm.unsupported.method", function.owner_type,
            fmt::format("function '{}' is a member function with a receiver", function.name)});
    if (function.calling_convention != function_cc_unspecified && function.calling_convention != function_cc_c)
        return fail(Analysis{{}, "wasm.unsupported.calling_convention", function.owner_type,
            fmt::format("function '{}' uses calling convention {}", function.name, function.calling_convention)});

    WasmFunction out;
    out.name = function.name;
    out.signature = function_signature(function);
    out.return_type = function.return_type;

    for (const Parameter &parameter : function.params) {
        const Analysis analysis = analyze(parameter.type_id, ValuePosition::PARAMETER);
        if (!analysis.ok()) return fail(analysis);
        if (analysis.canonical.kind == CanonicalKind::VOID)
            return fail(Analysis{{}, "wasm.unsupported.primitive", parameter.type_id,
                fmt::format("function '{}' has a void parameter", function.name)});
        out.parameters.push_back(parameter.type_id);
    }

    if (!(function.return_type == Hash128{})) {
        const Analysis analysis = analyze(function.return_type, ValuePosition::RETURN);
        if (!analysis.ok()) return fail(analysis);
    }

    if (m_function_names.count(function.name) != 0)
        return fail(Analysis{{}, "wasm.unsupported.overload", source,
            fmt::format("function name '{}' is not unique in the WASM-safe surface", function.name)});

    m_function_names.insert(function.name);
    m_contract.functions.push_back(std::move(out));
    return true;
}

void Analyzer::classify_interfaces() {
    for (const InterfaceRecord &record : m_module.interfaces) {
        WasmInterface out;
        out.id = record.id;
        out.version = record.version;
        bool safe = true;
        for (uint32_t i = 0; i < record.method_count; ++i) {
            const InterfaceMethod &method = m_module.interface_methods[record.method_begin + i];
            const Hash128 source = method_source(method);
            bool method_safe = true;

            for (size_t parameter_index = 0; parameter_index < method.parameters.size(); ++parameter_index) {
                if (parameter_index == 0) {
                    // The first parameter is the object receiver. The guest sees
                    // an opaque u64 handle, not a host pointer.
                    const Type *receiver = find_type(m_module, method.parameters[parameter_index].type_id);
                    if (receiver != nullptr && receiver->kind == TypeKind::POINTER) continue;
                }
                const Analysis analysis = analyze(method.parameters[parameter_index].type_id, ValuePosition::PARAMETER);
                if (!analysis.ok()) {
                    report(analysis, source);
                    method_safe = false;
                    break;
                }
                if (analysis.canonical.kind == CanonicalKind::VOID) {
                    report(Analysis{{}, "wasm.unsupported.primitive", method.parameters[parameter_index].type_id,
                               fmt::format("interface method '{}' has a void parameter", method.name)},
                        source);
                    method_safe = false;
                    break;
                }
            }

            if (method_safe && !(method.return_type == Hash128{})) {
                const Analysis analysis = analyze(method.return_type, ValuePosition::RETURN);
                if (!analysis.ok()) {
                    report(analysis, source);
                    method_safe = false;
                }
            }

            if (!method_safe) {
                safe = false;
                break;
            }
            out.methods.push_back({method.slot, method.name, method_signature(method)});
        }
        if (safe) m_contract.interfaces.push_back(std::move(out));
    }
}

void Analyzer::collect_interface_signatures() {
    for (const InterfaceRecord &record : m_module.interfaces)
        for (uint32_t i = 0; i < record.method_count; ++i)
            m_interface_signatures.push_back(method_signature(m_module.interface_methods[record.method_begin + i]));
}

Analysis Analyzer::analyze(Hash128 type_id, ValuePosition position) {
    const Type *type = find_type(m_module, type_id);
    if (type == nullptr)
        return Analysis{{}, "wasm.unsupported.unknown_type", type_id,
            fmt::format("type {} is not recorded in the artifact", hash_string(type_id))};

    if (is_stl_name(type->name))
        return Analysis{
            {}, "wasm.unsupported.stl", type_id, fmt::format("STL type '{}' has no WASM canonical form", type->name)};
    if (is_owned_view(*type))
        return Analysis{{}, "wasm.unsupported.owned_view", type_id,
            fmt::format("owned view '{}' must be copied or converted to a handle by the bridge", type->name)};

    if (is_string_view(*type)) {
        if (type->string_encoding != string_encoding_absent && type->string_encoding != 0)
            return Analysis{{}, "wasm.unsupported.non_utf8_string", type_id,
                fmt::format("string view '{}' has encoding {}; profile v1 accepts UTF-8 only", type->name,
                    type->string_encoding)};
        if (type->name == "abix_str16" || type->name == "abix_str32")
            return Analysis{{}, "wasm.unsupported.non_utf8_string", type_id,
                fmt::format("string view '{}' is not UTF-8", type->name)};
        if (position == ValuePosition::FIELD)
            return Analysis{{}, "wasm.unsupported.non_pod_record", type_id,
                fmt::format("string view '{}' is not allowed inside a flat POD record", type->name)};
        if (position == ValuePosition::RETURN)
            return Analysis{{}, "wasm.unsupported.borrowed_view", type_id,
                fmt::format("string view '{}' is borrowed; v1 copies borrowed views in but not out", type->name)};
        return Analysis{
            {CanonicalKind::STRING, 16, {}},
            nullptr, type_id, {}
        };
    }

    if (is_span_view(*type)) {
        if (position == ValuePosition::FIELD)
            return Analysis{{}, "wasm.unsupported.non_pod_record", type_id,
                fmt::format("span view '{}' is not allowed inside a flat POD record", type->name)};
        if (position == ValuePosition::RETURN)
            return Analysis{{}, "wasm.unsupported.borrowed_view", type_id,
                fmt::format("span view '{}' is borrowed; v1 copies borrowed views in but not out", type->name)};
        const Hash128 element = canonical_span_element(m_module, *type);
        if (element == Hash128{})
            return Analysis{{}, "wasm.unsupported.unknown_type", type_id,
                fmt::format("span view '{}' does not record its element type", type->name)};
        const Analysis element_analysis = analyze(element, ValuePosition::FIELD);
        if (!element_analysis.ok()) return element_analysis;
        if (!is_scalar_kind(element_analysis.canonical.kind)
            && element_analysis.canonical.kind != CanonicalKind::RECORD)
            return Analysis{{}, "wasm.unsupported.non_pod_record", type_id,
                fmt::format("span view '{}' has a non-POD element", type->name)};
        return Analysis{
            {CanonicalKind::SPAN, 8, element},
            nullptr, type_id, {}
        };
    }

    if ((type->flags & type_opaque) != 0)
        return Analysis{
            {CanonicalKind::HANDLE, 8, {}},
            nullptr, type_id, {}
        };

    switch (type->kind) {
        case TypeKind::PRIMITIVE: {
            const CanonicalType canonical = canonical_type(m_module, type_id);
            if (canonical.kind == CanonicalKind::UNSUPPORTED)
                return Analysis{{}, "wasm.unsupported.primitive", type_id,
                    fmt::format("primitive '{}' has no WASM canonical form", type->name)};
            return Analysis{canonical, nullptr, type_id, {}};
        }
        case TypeKind::ENUM:
            return Analysis{
                {CanonicalKind::ENUM, 4, {}},
                nullptr, type_id, {}
            };
        case TypeKind::RECORD:
            if (is_optional_type(*type)) return analyze_optional(*type);
            return analyze_record(*type);
        case TypeKind::POINTER:
            return Analysis{{}, "wasm.unsupported.pointer", type_id,
                fmt::format("host pointer '{}' cannot cross the WASM boundary", type->name)};
        case TypeKind::ARRAY: {
            if (!m_options.nested_records)
                return Analysis{{}, "wasm.unsupported.fixed_array", type_id,
                    fmt::format("fixed array '{}' requires --wasm-feature nested-records", type->name)};
            if (type->array_count == 0 || type->element_type == Hash128{})
                return Analysis{{}, "wasm.unsupported.fixed_array", type_id,
                    fmt::format("fixed array '{}' does not record its element type or count", type->name)};
            const Analysis element = analyze(type->element_type, ValuePosition::FIELD);
            if (!element.ok()) return element;
            if (!is_scalar_kind(element.canonical.kind) && element.canonical.kind != CanonicalKind::RECORD)
                return Analysis{{}, "wasm.unsupported.non_pod_record", type_id,
                    fmt::format("fixed array '{}' has a non-POD element", type->name)};
            const CanonicalType canonical = canonical_type(m_module, type_id);
            if (canonical.kind != CanonicalKind::ARRAY)
                return Analysis{{}, "wasm.unsupported.fixed_array", type_id,
                    fmt::format("fixed array '{}' has no canonical form", type->name)};
            add_shape_type(*type, canonical);
            return Analysis{canonical, nullptr, type_id, {}};
        }
        case TypeKind::FUNC:
            return Analysis{{}, "wasm.unsupported.function_pointer", type_id,
                fmt::format("function pointer '{}' cannot cross the WASM boundary", type->name)};
        default:
            return Analysis{{}, "wasm.unsupported.unknown_type", type_id,
                fmt::format("type '{}' has no WASM canonical form", type->name)};
    }
}

Analysis Analyzer::analyze_record(const Type &type) {
    if ((type.flags & type_polymorphic) != 0)
        return Analysis{{}, "wasm.unsupported.vtable", type.id, fmt::format("record '{}' is polymorphic", type.name)};
    if ((type.flags & type_template_primary) != 0)
        return Analysis{{}, "wasm.unsupported.non_pod_record", type.id,
            fmt::format("record '{}' is a template primary", type.name)};
    if (type.field_count == 0)
        return Analysis{
            {}, "wasm.unsupported.non_pod_record", type.id, fmt::format("record '{}' has no scalar fields", type.name)};

    WasmType out;
    out.type_id = type.id;
    uint32_t offset = 0;
    std::vector<uint32_t> host_offsets;
    host_offsets.reserve(type.field_count);

    for (uint32_t i = 0; i < type.field_count; ++i) {
        const Field &field = m_module.fields[type.field_begin + i];
        if ((field.flags & field_base) != 0)
            return Analysis{{}, "wasm.unsupported.non_pod_record", field.type_id,
                fmt::format("record '{}' has a base subobject", type.name)};
        if ((field.flags & field_bitfield) != 0)
            return Analysis{{}, "wasm.unsupported.bitfield", field.type_id,
                fmt::format("record '{}' field '{}' is a bitfield", type.name, field.name)};
        if (std::find(host_offsets.begin(), host_offsets.end(), field.offset) != host_offsets.end())
            return Analysis{{}, "wasm.unsupported.union", field.type_id,
                fmt::format("record '{}' has overlapping fields; a union has no v1 canonical form", type.name)};
        host_offsets.push_back(field.offset);

        const Type *field_type = find_type(m_module, field.type_id);
        if (field_type == nullptr)
            return Analysis{{}, "wasm.unsupported.unknown_type", field.type_id,
                fmt::format("record '{}' field '{}' references an unknown type", type.name, field.name)};
        if (is_stl_name(field_type->name))
            return Analysis{{}, "wasm.unsupported.stl", field.type_id,
                fmt::format("record '{}' field '{}' is an STL type", type.name, field.name)};
        if (is_owned_view(*field_type))
            return Analysis{{}, "wasm.unsupported.owned_view", field.type_id,
                fmt::format("record '{}' field '{}' is an owned view", type.name, field.name)};
        if (is_string_view(*field_type) || is_span_view(*field_type))
            return Analysis{{}, "wasm.unsupported.non_pod_record", field.type_id,
                fmt::format("record '{}' field '{}' is a dynamic view; v1 records are flat", type.name, field.name)};
        const Analysis field_analysis = analyze(field.type_id, ValuePosition::FIELD);
        if (!field_analysis.ok()) return field_analysis;
        if (!m_options.nested_records && is_aggregate_kind(field_analysis.canonical.kind))
            return Analysis{{}, "wasm.unsupported.non_pod_record", field.type_id,
                fmt::format("record '{}' field '{}' requires --wasm-feature nested-records", type.name, field.name)};
        if (!is_scalar_kind(field_analysis.canonical.kind) && !is_aggregate_kind(field_analysis.canonical.kind))
            return Analysis{{}, "wasm.unsupported.non_pod_record", field.type_id,
                fmt::format("record '{}' field '{}' is not a POD value", type.name, field.name)};

        out.fields.push_back({field.name, field.type_id, offset});
        offset += field_analysis.canonical.size;
    }

    out.canonical_size = offset;
    add_type(std::move(out));
    return Analysis{
        {CanonicalKind::RECORD, offset, {}},
        nullptr, type.id, {}
    };
}

Analysis Analyzer::analyze_optional(const Type &type) {
    if (!m_options.nested_records)
        return Analysis{{}, "wasm.unsupported.non_pod_record", type.id,
            fmt::format("optional '{}' requires --wasm-feature nested-records", type.name)};
    const Field *value = find_field(m_module, type, "value");
    const Field *discriminant = find_field(m_module, type, "discriminant");
    const Field *reserved = find_field(m_module, type, "reserved");
    if (value == nullptr || discriminant == nullptr || reserved == nullptr)
        return Analysis{{}, "wasm.unsupported.non_pod_record", type.id,
            fmt::format("optional '{}' is missing its canonical fields", type.name)};
    const Analysis element = analyze(value->type_id, ValuePosition::FIELD);
    if (!element.ok()) return element;
    if (!is_scalar_kind(element.canonical.kind) && element.canonical.kind != CanonicalKind::RECORD)
        return Analysis{{}, "wasm.unsupported.non_pod_record", type.id,
            fmt::format("optional '{}' has a non-POD value", type.name)};
    const CanonicalType canonical = canonical_type(m_module, type.id);
    if (canonical.kind != CanonicalKind::OPTIONAL)
        return Analysis{{}, "wasm.unsupported.non_pod_record", type.id,
            fmt::format("optional '{}' has no canonical form", type.name)};
    add_shape_type(type, canonical);
    return Analysis{canonical, nullptr, type.id, {}};
}

void Analyzer::add_shape_type(const Type &type, const CanonicalType &canonical) {
    WasmType out;
    out.type_id = type.id;
    out.canonical_size = canonical.size;
    if (canonical.kind == CanonicalKind::ARRAY) {
        out.kind = WasmTypeKind::ARRAY;
        out.element_type = type.element_type;
        out.element_count = type.array_count;
        const CanonicalType element = canonical_type(m_module, type.element_type);
        for (uint32_t i = 0; i < type.array_count; ++i)
            out.fields.push_back({fmt::format("[{}]", i), type.element_type, i * element.size});
    } else if (canonical.kind == CanonicalKind::OPTIONAL) {
        out.kind = WasmTypeKind::OPTIONAL;
        out.element_type = canonical.element;
        out.element_count = 1;
        const Field *discriminant = find_field(m_module, type, "discriminant");
        const Field *reserved = find_field(m_module, type, "reserved");
        out.fields.push_back({"discriminant", discriminant->type_id, 0});
        out.fields.push_back({"reserved", reserved->type_id, 4});
        out.fields.push_back({"value", canonical.element, 8});
    }
    add_type(std::move(out));
}

void Analyzer::add_type(WasmType type) {
    for (const WasmType &existing : m_contract.types)
        if (existing.type_id == type.type_id) return;
    m_contract.types.push_back(std::move(type));
}

bool Analyzer::is_interface_method_function(const Function &function) const {
    const Hash128 signature = function_signature(function);
    return std::find(m_interface_signatures.begin(), m_interface_signatures.end(), signature)
        != m_interface_signatures.end();
}

bool Analyzer::is_pointer_receiver(const Function &function) const {
    if (function.params.empty()) return false;
    const Type *first = find_type(m_module, function.params.front().type_id);
    return first != nullptr && first->kind == TypeKind::POINTER;
}

Hash128 Analyzer::function_source(const Function &function) const {
    if (source_origin(function.owner_type) != nullptr) return function.owner_type;
    for (const Parameter &parameter : function.params)
        if (source_origin(parameter.type_id) != nullptr) return parameter.type_id;
    if (source_origin(function.return_type) != nullptr) return function.return_type;
    return function.owner_type;
}

Hash128 Analyzer::method_source(const InterfaceMethod &method) const {
    for (const Parameter &parameter : method.parameters)
        if (source_origin(parameter.type_id) != nullptr) return parameter.type_id;
    if (source_origin(method.return_type) != nullptr) return method.return_type;
    return method.interface_id;
}

const SourceOrigin *Analyzer::source_origin(Hash128 type_id) const {
    if (const SourceOrigin *origin = find_source_origin(m_module, type_id)) return origin;
    for (const PointeeRef &pointee : m_module.pointees)
        if (pointee.pointer == type_id) {
            if (const SourceOrigin *origin = find_source_origin(m_module, pointee.pointee)) return origin;
        }
    return nullptr;
}

void Analyzer::report(const Analysis &analysis, Hash128 fallback) {
    const Severity severity = m_options.strict ? Severity::ERROR : Severity::WARNING;
    add_diagnostic(analysis.code, severity, analysis.message, analysis.source, fallback);
}

void Analyzer::add_diagnostic(
    const char *code, Severity severity, std::string message, Hash128 source, Hash128 fallback) {
    Diagnostic diagnostic;
    diagnostic.severity = severity;
    diagnostic.code = code == nullptr ? "wasm.unsupported.unknown_type" : code;
    diagnostic.stage = "backend";
    diagnostic.message = std::move(message);
    const SourceOrigin *origin = source_origin(source);
    if (origin == nullptr && !(fallback == Hash128{})) origin = source_origin(fallback);
    if (origin != nullptr) {
        diagnostic.file = origin->file;
        diagnostic.line = origin->line;
        diagnostic.column = origin->column;
    }
    for (const Diagnostic &existing : m_diagnostics)
        if (existing.code == diagnostic.code
            && existing.message == diagnostic.message
            && existing.file == diagnostic.file
            && existing.line == diagnostic.line
            && existing.column == diagnostic.column)
            return;
    m_diagnostics.push_back(std::move(diagnostic));
}

}   // namespace

bool classify_wasm_contract(const ABIModule &module, const ClassifyOptions &options, WasmContract &contract,
    diagnostics::DiagnosticList &diagnostics) {
    contract = WasmContract{};
    contract.profile_version = options.profile_version;
    contract.contract_version = options.contract_version;
    Analyzer analyzer(module, options, contract, diagnostics);
    return analyzer.run();
}

}   // namespace skl::amc::lang::wasm
