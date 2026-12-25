// Shared source-attribute sidecar writer for all language providers.
//
// C++ and Rust source attributes both validate their arguments and emit the
// same `.attrs.toml` schema for the compilation stage, so the writer lives in
// one place instead of being duplicated by each frontend.
module;

#include <cerrno>
#include <cstdlib>
#include <initializer_list>
#include <string>
#include <vector>

#include <llvm/Support/FileSystem.h>
#include <llvm/Support/raw_ostream.h>

module skl.amc.frontend;

import skl.amc.impl;

namespace skl::amc::frontend {

bool write_source_attribute_sidecar(const std::string &output_path,
    const std::vector<skl::amc::lang::frontend::cpp::SourceAttribute> &attributes,
    const std::vector<SourceOrigin> &frontend_origins, std::string &error) {
    if (attributes.empty() && frontend_origins.empty()) return true;
    const auto toml_string = [](const std::string &value) {
        std::string out = "\"";
        for (const char c : value) {
            if (c == '\\' || c == '"') {
                out.push_back('\\');
                out.push_back(c);
            } else if (c == '\n') {
                out += "\\n";
            } else if (c == '\r') {
                out += "\\r";
            } else if (c == '\t') {
                out += "\\t";
            } else {
                out.push_back(c);
            }
        }
        out.push_back('"');
        return out;
    };
    std::string origin_rows;
    const auto add_origin = [&](const std::string &table, const std::string &identity, const std::string &attribute,
                                const std::string &value, const std::string &file, unsigned line, unsigned column) {
        if (table.empty() || identity.empty()) return;
        origin_rows += "\n[[source_origin]]\n";
        origin_rows += "table = " + toml_string(table) + "\n";
        origin_rows += "identity = " + toml_string(identity) + "\n";
        if (!attribute.empty()) origin_rows += "attribute = " + toml_string(attribute) + "\n";
        if (!value.empty()) origin_rows += "value = " + toml_string(value) + "\n";
        origin_rows += "file = " + toml_string(file) + "\n";
        origin_rows += "line = " + std::to_string(line) + "\n";
        origin_rows += "column = " + std::to_string(column) + "\n";
    };
    const auto add_attribute_origin = [&](const std::string &table, const std::string &identity,
                                          const skl::amc::lang::frontend::cpp::SourceAttribute &attribute,
                                          const std::string &value = {}) {
        add_origin(table, identity, attribute.ns + "(" + attribute.kind + ")", value, attribute.file, attribute.line,
            attribute.column);
    };
    for (const auto &origin : frontend_origins)
        add_origin(
            origin.table, origin.identity, origin.attribute, origin.value, origin.file, origin.line, origin.column);
    const auto fail_at = [&](const skl::amc::lang::frontend::cpp::SourceAttribute &attribute,
                             const std::string &message) {
        error = (attribute.file.empty() ? std::string("source attribute")
                                        : attribute.file
                                              + ":"
                                              + std::to_string(attribute.line)
                                              + ":"
                                              + std::to_string(attribute.column)
                                              + ": ")
              + message;
        return false;
    };
    const auto arg_of = [](const skl::amc::lang::frontend::cpp::SourceAttribute &attribute, const char *name) {
        for (const auto &arg : attribute.args)
            if (arg.name == name) return &arg;
        return static_cast<const skl::amc::lang::frontend::cpp::SourceAttributeArg *>(nullptr);
    };
    const auto check_args = [&](const skl::amc::lang::frontend::cpp::SourceAttribute &attribute,
                                std::initializer_list<const char *> allowed) {
        for (const auto &arg : attribute.args) {
            bool found = false;
            for (const char *name : allowed)
                if (arg.name == name) {
                    found = true;
                    break;
                }
            if (!found)
                return fail_at(attribute, "unknown argument `" + arg.name + "` in [[abix(" + attribute.kind + ")]]");
        }
        return true;
    };
    const auto string_arg = [&](const skl::amc::lang::frontend::cpp::SourceAttribute &attribute, const char *name,
                                std::string &value, bool required, const std::string &fallback) {
        if (const auto *arg = arg_of(attribute, name)) {
            if (arg->kind != skl::amc::lang::frontend::cpp::SourceAttributeArg::Kind::STRING)
                return fail_at(attribute, std::string("argument `") + name + "` must be a string");
            value = arg->value;
            return true;
        }
        if (required && fallback.empty()) return fail_at(attribute, std::string("missing argument `") + name + "`");
        value = fallback;
        return true;
    };
    const auto integer_arg = [&](const skl::amc::lang::frontend::cpp::SourceAttribute &attribute, const char *name,
                                 int64_t &value, bool required, int64_t fallback) {
        if (const auto *arg = arg_of(attribute, name)) {
            if (arg->kind != skl::amc::lang::frontend::cpp::SourceAttributeArg::Kind::INTEGER)
                return fail_at(attribute, std::string("argument `") + name + "` must be an integer");
            char *end = nullptr;
            errno = 0;
            const long long parsed = std::strtoll(arg->value.c_str(), &end, 10);
            if (errno != 0 || end == arg->value.c_str() || *end != '\0')
                return fail_at(attribute, std::string("invalid integer for `") + name + "`");
            value = static_cast<int64_t>(parsed);
            return true;
        }
        if (required) return fail_at(attribute, std::string("missing argument `") + name + "`");
        value = fallback;
        return true;
    };
    const auto array_arg = [&](const skl::amc::lang::frontend::cpp::SourceAttribute &attribute, const char *name,
                               std::vector<std::string> &items, bool required) {
        if (const auto *arg = arg_of(attribute, name)) {
            if (arg->kind != skl::amc::lang::frontend::cpp::SourceAttributeArg::Kind::ARRAY)
                return fail_at(attribute, std::string("argument `") + name + "` must be an array of strings");
            items = arg->items;
            return true;
        }
        if (required) return fail_at(attribute, std::string("missing argument `") + name + "`");
        items.clear();
        return true;
    };
    const auto emit_string_array = [&](std::vector<std::string> &items, std::string &out) {
        out += "[";
        for (size_t i = 0; i < items.size(); ++i) {
            if (i != 0) out += ", ";
            out += toml_string(items[i]);
        }
        out += "]";
    };
    const auto emit_domain_or_condition = [&](const skl::amc::lang::frontend::cpp::SourceAttribute &attribute,
                                              const char *name, bool required, std::string &out) {
        if (const auto *arg = arg_of(attribute, name)) {
            if (arg->kind == skl::amc::lang::frontend::cpp::SourceAttributeArg::Kind::STRING) {
                out += " = " + toml_string(arg->value);
                return true;
            }
            if (arg->kind == skl::amc::lang::frontend::cpp::SourceAttributeArg::Kind::INTEGER) {
                out += " = " + arg->value;
                return true;
            }
            return fail_at(attribute, std::string("argument `") + name + "` must be a string or integer");
        }
        if (required) return fail_at(attribute, std::string("missing argument `") + name + "`");
        return true;
    };

    std::string sidecar = "# Source attributes generated by AMC.\n";
    for (const auto &attribute : attributes) {
        if (attribute.ns == "amc" && attribute.kind == "expose" && attribute.args.empty()) {
            // Record selection marker; the type stays a plain data record.
            add_attribute_origin("expose", attribute.declaration, attribute);
            continue;
        }
        if (attribute.ns == "amc" && attribute.kind == "ignore") {
            // Applied directly by the frontend's ignore list; only provenance
            // is recorded in the sidecar.
            add_attribute_origin("ignore", attribute.declaration, attribute);
            if (attribute.valid) {
                std::string reason;
                for (const auto &arg : attribute.args)
                    if (arg.name == "reason"
                        && arg.kind == skl::amc::lang::frontend::cpp::SourceAttributeArg::Kind::STRING)
                        reason = arg.value;
                sidecar += "\n[[ignore]]\ndeclaration = " + toml_string(attribute.declaration) + "\n";
                if (!reason.empty()) sidecar += "reason = " + toml_string(reason) + "\n";
            }
            continue;
        }
        if (attribute.ns == "amc" && attribute.kind == "adapt") {
            // Slot-level adaptation is applied and validated by the extractor;
            // record its provenance without emitting a module-level [[adapt]].
            std::string param = "?";
            std::string target;
            for (const auto &arg : attribute.args) {
                if (arg.name == "param")
                    param = arg.value;
                else if (arg.name == "target")
                    target = arg.value;
            }
            add_attribute_origin("adapt", attribute.declaration + "(" + param + ")", attribute, target);
            continue;
        }
        if (!attribute.valid) return fail_at(attribute, "invalid source attribute: " + attribute.reason);
        if (attribute.ns != "abix")
            return fail_at(attribute, "unsupported source attribute namespace: " + attribute.ns);
        if (attribute.kind == "interface") {
            if (!check_args(attribute, {"name", "version", "methods"})) return false;
            std::string name;
            if (!string_arg(attribute, "name", name, !attribute.declaration_is_record,
                    attribute.declaration_is_record ? attribute.declaration : std::string{}))
                return false;
            if (name.empty()) return fail_at(attribute, "[[abix(interface)]] requires name");
            int64_t version = 1;
            if (!integer_arg(attribute, "version", version, false, 1)) return false;
            std::vector<std::string> methods;
            if (!array_arg(attribute, "methods", methods, true)) return false;
            if (methods.empty()) return fail_at(attribute, "[[abix(interface)]] requires at least one method");
            sidecar += "\n[[interface]]\nname = "
                     + toml_string(name)
                     + "\nversion = "
                     + std::to_string(version)
                     + "\nmethods = ";
            emit_string_array(methods, sidecar);
            sidecar += "\n";
            add_attribute_origin("interface", name, attribute);
        } else if (attribute.kind == "implements") {
            if (!check_args(attribute, {"interface", "interface_ref", "type", "methods"})) return false;
            std::string interface_name, interface_ref, type_name;
            if (!string_arg(attribute, "interface", interface_name, false, "")) return false;
            if (!string_arg(attribute, "interface_ref", interface_ref, false, "")) return false;
            if (interface_name.empty() == interface_ref.empty())
                return fail_at(attribute, "[[abix(implements)]] requires exactly one of interface or interface_ref");
            if (!string_arg(attribute, "type", type_name, !attribute.declaration_is_record,
                    attribute.declaration_is_record ? attribute.declaration : std::string{}))
                return false;
            if (type_name.empty()) return fail_at(attribute, "[[abix(implements)]] requires type");
            std::vector<std::string> methods;
            if (!array_arg(attribute, "methods", methods, true)) return false;
            if (methods.empty()) return fail_at(attribute, "[[abix(implements)]] requires methods");
            sidecar += "\n[[implements]]\n";
            if (!interface_name.empty()) sidecar += "interface = " + toml_string(interface_name) + "\n";
            if (!interface_ref.empty()) sidecar += "interface_ref = " + toml_string(interface_ref) + "\n";
            sidecar += "type = " + toml_string(type_name) + "\nmethods = ";
            emit_string_array(methods, sidecar);
            sidecar += "\n";
            add_attribute_origin(
                "implements", type_name + "#" + (interface_name.empty() ? interface_ref : interface_name), attribute);
        } else if (attribute.kind == "owned") {
            if (!check_args(attribute, {"type", "create", "destroy", "semantics"})) return false;
            std::string type_name, create, destroy, semantics;
            if (!string_arg(attribute, "type", type_name, !attribute.declaration_is_record,
                    attribute.declaration_is_record ? attribute.declaration : std::string{}))
                return false;
            if (type_name.empty()) return fail_at(attribute, "[[abix(owned)]] requires type");
            if (!string_arg(attribute, "create", create, false, "")) return false;
            if (!string_arg(attribute, "destroy", destroy, false, "")) return false;
            if (!string_arg(attribute, "semantics", semantics, false, "")) return false;
            sidecar += "\n[[owned]]\ntype = " + toml_string(type_name) + "\n";
            if (!create.empty()) sidecar += "create = " + toml_string(create) + "\n";
            if (!destroy.empty()) sidecar += "destroy = " + toml_string(destroy) + "\n";
            if (!semantics.empty()) sidecar += "semantics = " + toml_string(semantics) + "\n";
            add_attribute_origin("owned", type_name, attribute);
        } else if (attribute.kind == "contract") {
            if (!check_args(attribute, {"function", "returns", "release", "params"})) return false;
            std::string function, returns, release;
            if (!string_arg(attribute, "function", function, false, attribute.declaration)) return false;
            if (function.empty()) return fail_at(attribute, "[[abix(contract)]] requires function");
            if (!string_arg(attribute, "returns", returns, false, "")) return false;
            if (!string_arg(attribute, "release", release, false, "")) return false;
            std::vector<std::string> params;
            if (!array_arg(attribute, "params", params, false)) return false;
            sidecar += "\n[[contract]]\nfunction = " + toml_string(function) + "\n";
            if (!returns.empty()) sidecar += "returns = " + toml_string(returns) + "\n";
            if (!release.empty()) sidecar += "release = " + toml_string(release) + "\n";
            if (arg_of(attribute, "params") != nullptr) {
                sidecar += "params = ";
                emit_string_array(params, sidecar);
                sidecar += "\n";
            }
            add_attribute_origin("contract", function, attribute);
        } else if (attribute.kind == "error") {
            if (!check_args(attribute, {"function", "domain", "condition", "error_set", "status", "success", "value"}))
                return false;
            std::string function, error_set, status;
            if (!string_arg(attribute, "function", function, false, attribute.declaration)) return false;
            if (function.empty()) return fail_at(attribute, "[[abix(error)]] requires function");
            if (!string_arg(attribute, "error_set", error_set, false, "")) return false;
            if (!string_arg(attribute, "status", status, false, "")) return false;
            int64_t success = 0, value = -1;
            if (!integer_arg(attribute, "success", success, false, 0)) return false;
            if (!integer_arg(attribute, "value", value, false, -1)) return false;
            sidecar += "\n[[error]]\nfunction = " + toml_string(function) + "\n";
            sidecar += "domain";
            if (!emit_domain_or_condition(attribute, "domain", true, sidecar)) return false;
            sidecar += "\n";
            if (arg_of(attribute, "condition") != nullptr) {
                sidecar += "condition";
                if (!emit_domain_or_condition(attribute, "condition", false, sidecar)) return false;
                sidecar += "\n";
            }
            if (!error_set.empty()) sidecar += "error_set = " + toml_string(error_set) + "\n";
            if (!status.empty()) sidecar += "status = " + toml_string(status) + "\n";
            if (arg_of(attribute, "success") != nullptr) sidecar += "success = " + std::to_string(success) + "\n";
            if (arg_of(attribute, "value") != nullptr) sidecar += "value = " + std::to_string(value) + "\n";
            add_attribute_origin("error", function, attribute);
        } else if (attribute.kind == "error-set") {
            if (!check_args(attribute, {"name", "domain", "condition", "codes"})) return false;
            std::string name;
            if (!string_arg(attribute, "name", name, !attribute.declaration_is_record,
                    attribute.declaration_is_record ? attribute.declaration : std::string{}))
                return false;
            if (name.empty()) return fail_at(attribute, "[[abix(error-set)]] requires name");
            sidecar += "\n[[error-set]]\nname = " + toml_string(name) + "\n";
            if (arg_of(attribute, "domain") != nullptr) {
                sidecar += "domain";
                if (!emit_domain_or_condition(attribute, "domain", false, sidecar)) return false;
                sidecar += "\n";
            }
            if (arg_of(attribute, "condition") != nullptr) {
                sidecar += "condition";
                if (!emit_domain_or_condition(attribute, "condition", false, sidecar)) return false;
                sidecar += "\n";
            }
            if (const auto *codes_arg = arg_of(attribute, "codes")) {
                if (codes_arg->kind == skl::amc::lang::frontend::cpp::SourceAttributeArg::Kind::ARRAY
                    && codes_arg->items.empty()) {
                    // An explicit empty code list is the same as omitting it.
                } else if (codes_arg->kind != skl::amc::lang::frontend::cpp::SourceAttributeArg::Kind::TABLE_ARRAY) {
                    return fail_at(attribute, "argument `codes` must be an array of tables");
                } else {
                    sidecar += "code = [\n";
                    for (const auto &table : codes_arg->tables) {
                        const skl::amc::lang::frontend::cpp::SourceAttributeArg::Field *field_name = nullptr;
                        const skl::amc::lang::frontend::cpp::SourceAttributeArg::Field *field_value = nullptr;
                        const skl::amc::lang::frontend::cpp::SourceAttributeArg::Field *field_condition = nullptr;
                        for (const auto &field : table) {
                            if (field.name == "name")
                                field_name = &field;
                            else if (field.name == "value")
                                field_value = &field;
                            else if (field.name == "condition")
                                field_condition = &field;
                            else
                                return fail_at(attribute,
                                    "unknown field `" + field.name + "` in `codes` table of [[abix(error-set)]]");
                        }
                        if (field_name == nullptr
                            || field_name->kind != skl::amc::lang::frontend::cpp::SourceAttributeArg::Kind::STRING
                            || field_name->value.empty())
                            return fail_at(attribute, "each `codes` table requires a non-empty string `name`");
                        if (field_value == nullptr
                            || field_value->kind != skl::amc::lang::frontend::cpp::SourceAttributeArg::Kind::INTEGER)
                            return fail_at(attribute, "each `codes` table requires an integer `value`");
                        char *end = nullptr;
                        errno = 0;
                        const long long parsed = std::strtoll(field_value->value.c_str(), &end, 10);
                        if (errno != 0
                            || end == field_value->value.c_str()
                            || *end != '\0'
                            || parsed <= 0
                            || parsed > INT32_MAX)
                            return fail_at(
                                attribute, "`codes` value must be a positive i32 for `" + field_name->value + "`");
                        std::string condition_text;
                        if (field_condition != nullptr) {
                            if (field_condition->kind
                                == skl::amc::lang::frontend::cpp::SourceAttributeArg::Kind::STRING)
                                condition_text = "condition = " + toml_string(field_condition->value);
                            else if (field_condition->kind
                                     == skl::amc::lang::frontend::cpp::SourceAttributeArg::Kind::INTEGER)
                                condition_text = "condition = " + field_condition->value;
                            else
                                return fail_at(attribute, "`condition` in a `codes` table must be a string or integer");
                        }
                        sidecar += "  { name = " + toml_string(field_name->value) + ", value = " + field_value->value;
                        if (!condition_text.empty()) sidecar += ", " + condition_text;
                        sidecar += " },\n";
                    }
                    sidecar += "]\n";
                }
            }
            add_attribute_origin("error-set", name, attribute);
        } else {
            return fail_at(attribute, "unsupported [[abix(...)]] attribute kind: " + attribute.kind);
        }
    }
    const std::string path = output_path + ".attrs.toml";
    std::error_code ec;
    llvm::raw_fd_ostream out(path, ec, llvm::sys::fs::OF_Text);
    if (ec) {
        error = "cannot write source attribute sidecar: " + path + ": " + ec.message();
        return false;
    }
    out << sidecar << origin_rows;
    out.close();
    if (out.has_error()) {
        error = "cannot write source attribute sidecar: " + path + ": " + out.error().message();
        return false;
    }
    return true;
}

bool write_source_origin_sidecar(
    const std::string &output_path, const std::vector<SourceOrigin> &frontend_origins, std::string &error) {
    return write_source_attribute_sidecar(
        output_path, std::vector<skl::amc::lang::frontend::cpp::SourceAttribute>{}, frontend_origins, error);
}

}   // namespace skl::amc::frontend
