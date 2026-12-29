#include "bundlelib.h"
#include "errormsg.hpp"
#include "type.h"
#include "vulir/model.hpp"
#include <span>

VulStaticTypeSignature parseTypeSignature(const string &type_str, const VulStaticConfigLib &config_lib) {
    const string prefix = string(UIntClassName) + "<";
    if (type_str.starts_with(prefix) && type_str.ends_with('>') && type_str.size() > prefix.size() + 1) {
        auto width = type_str.substr(prefix.size(), type_str.size() - prefix.size() - 1);
        return {string(UIntClassName), calculateConstexprValue(width, config_lib)};
    }
    return {type_str, 0};
}

VulStaticBundle staticalizeBundle(const vulir::Node &node, const VulStaticConfigLib &config_lib) {
    VulStaticBundle result;
    result.name = node.attrs.at("name");
    auto addMember = [&](const string &name, const string &type, std::span<const string> dims) {
        VulErrorContextGuard _err{"staticalizing member " + name};
        VulStaticBundleMember member{name, parseTypeSignature(type, config_lib), {}};
        for (const auto &dim_expr : dims) {
            VulErrorContextGuard _err{"calculating array dimension " + dim_expr};
            member.dims.push_back(calculateConstexprValue(dim_expr, config_lib));
        }
        result.members.push_back(std::move(member));
    };
    if (node.kind == "alias") {
        result.is_alias = true;
        std::span<const string> dims;
        if (node.dims) dims = *node.dims;
        addMember("target", node.attrs.at("type"), dims);
    } else if (node.kind == "struct") {
        for (const auto &member : node.members)
            addMember(member.name, member.type, member.dims);
    } else if (node.kind == "enum") {
        for (const auto &item : node.enum_items) {
            VulErrorContextGuard _err{"staticalizing enum member " + item.name};
            const auto value = item.value ? calculateConstexprValue(*item.value, config_lib) : 0;
            result.enum_members.push_back({item.name, value, item.value.has_value()});
        }
    } else throw VulException("Expected a type declaration, got " + node.kind);
    return result;
}
