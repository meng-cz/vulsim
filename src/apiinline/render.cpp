#include "render.hpp"
#include <unordered_set>

namespace apiinline {
string packedSlice(const string &root, const FlatField &field) {
    return uintExtractExpr(root, field.offset + field.width - 1, field.offset);
}

string packPort(const string &port, unsigned width, const vector<FlatField> &fields, const string &index) {
    string code = "  Int<" + std::to_string(width) + "> packed_" + port + " = 0;\n";
    for (const auto &f : fields)
        code += "  " + packedSlice("packed_" + port, f) + " = " + packFlatFieldValueExpr(f.name, f) + ";\n";
    return code + "  " + port + "[" + index + "] = packed_" + port + ";\n";
}

string uintExtractExpr(const string &var, uint32_t high, uint32_t low) {
    return var + ".at<" + std::to_string(high) + ", " + std::to_string(low) + ">()";
}

string castToLvalueTypeExpr(const string &lvalue_expr, const string &value_expr) {
    return "static_cast<typename std::remove_reference<decltype(" +
           lvalue_expr + ")>::type>(static_cast<uint64_t>(" + value_expr + "))";
}

string packFlatFieldValueExpr(const string &value_expr, const FlatField &field) {
    if (!field.enum_type.empty()) {
        return "Int<" + std::to_string(field.width) + ">(static_cast<uint64_t>(" + value_expr + "))";
    }
    return "Int<" + std::to_string(field.width) + ">(" + value_expr + ")";
}

string unpackFlatFieldValueExpr(
    const string &lvalue_expr,
    const string &value_expr,
    const FlatField &field
) {
    if (field.is_fixint) {
        return "Int<" + std::to_string(field.width) + ">(" + value_expr + ")";
    }
    if (!field.enum_type.empty()) {
        return "static_cast<" + field.enum_type + ">(Int<" +
               std::to_string(field.width) + ">(" + value_expr +
               ").template to<uint64_t>())";
    }
    if (field.width == 1) {
        return "ReduceOr(" + value_expr + ")";
    }
    return "Int<" + std::to_string(field.width) + ">(" + value_expr +
           ").template to<typename std::remove_reference<decltype(" +
           lvalue_expr + ")>::type>()";
}

string flatFieldValueExpr(const string &root, const string &flat_name) {
    if (flat_name == "value") {
        return root;
    }
    if (flat_name == root) {
        return root;
    }
    const string value_prefix = "value.";
    if (flat_name.rfind(value_prefix, 0) == 0) {
        return root + flat_name.substr(std::string("value").size());
    }
    const string value_index_prefix = "value[";
    if (flat_name.rfind(value_index_prefix, 0) == 0) {
        return root + flat_name.substr(std::string("value").size());
    }
    const string prefix = root + ".";
    if (flat_name.rfind(prefix, 0) == 0) {
        return root + "." + flat_name.substr(prefix.size());
    }
    return flat_name;
}

string enumDefaultValueExpr(
    const VulStaticTypeSignature &type,
    const VulStaticBundleLib &bundlelib
) {
    if (type.uint_length > 0) {
        return "";
    }
    string type_name = type.type;
    unordered_set<string> visited;
    for (int depth = 0; depth < 32 && !type_name.empty(); ++depth) {
        if (!visited.insert(type_name).second) {
            return "";
        }
        const VulStaticBundle *bundle = nullptr;
        for (const auto &item : bundlelib) {
            if (item.name == type_name) {
                bundle = &item;
                break;
            }
        }
        if (bundle == nullptr) {
            return "";
        }
        if (!bundle->enum_members.empty()) {
            return type.toString() + "::" + bundle->enum_members.front().name;
        }
        if (!bundle->is_alias || bundle->members.empty()) {
            return "";
        }
        const auto &alias = bundle->members.front();
        if (alias.type.uint_length > 0) {
            return "";
        }
        type_name = alias.type.type;
    }
    return "";
}

string defaultValueExprForType(
    const VulStaticTypeSignature &type,
    const VulStaticBundleLib &bundlelib
) {
    string enum_default = enumDefaultValueExpr(type, bundlelib);
    return enum_default.empty() ? "{}" : enum_default;
}

size_t findLogicSubmoduleFunctionStart(const string &code) {
    size_t logic_func_pos = code.find("\nvoid LogicSubModule_");
    if (logic_func_pos == string::npos) {
        return code.find("void LogicSubModule_");
    }
    return logic_func_pos + 1;
}

size_t findLogicSubmoduleBodyInsertion(const string &code) {
    size_t logic_func_pos = findLogicSubmoduleFunctionStart(code);
    if (logic_func_pos == string::npos) {
        return string::npos;
    }
    size_t body_pos = code.find(") {\n", logic_func_pos);
    if (body_pos == string::npos) {
        return string::npos;
    }
    return body_pos + 4;
}

InlineCode normalizeTemplateLambdaCalls(
    const vector<string> &lines,
    const VulDebugLocs &debug,
    InlineTokenCache *cache
) {
    InlineTokenCache local;
    const auto &tokens = (cache ? *cache : local).get(lines).tokens;
    unordered_set<string> template_lambdas;

    // A generated generic lambda has the token shape
    //   auto name = [captures]<template-parameters>(...)
    // Record its name so ordinary functions/templates remain untouched.
    for (int i = 0; i + 4 < static_cast<int>(tokens.size()); ++i) {
        if (tokens[i].spelling != "auto" ||
            tokens[i + 1].kind != CXToken_Identifier ||
            tokens[i + 2].spelling != "=" ||
            tokens[i + 3].spelling != "[") {
            continue;
        }
        const int capture_end = findMatching(tokens, i + 3, "[", "]");
        if (capture_end >= 0 &&
            capture_end + 1 < static_cast<int>(tokens.size()) &&
            tokens[capture_end + 1].spelling == "<") {
            template_lambdas.insert(tokens[i + 1].spelling);
        }
    }

    vector<Replacement> repls;
    for (int i = 0; i + 1 < static_cast<int>(tokens.size()); ++i) {
        if (tokens[i].kind != CXToken_Identifier ||
            template_lambdas.find(tokens[i].spelling) == template_lambdas.end() ||
            tokens[i + 1].spelling != "<") {
            continue;
        }
        repls.push_back(Replacement{
            tokens[i].end,
            tokens[i].end,
            ".template operator()"
        });
    }
    if (repls.empty()) {
        return {lines, debug};
    }
    return applyReplacementsWithDebug(lines, debug, std::move(repls));
}
} // namespace apiinline
