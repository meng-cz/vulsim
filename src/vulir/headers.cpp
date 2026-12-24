#include "project.hpp"
#include "kinds.hpp"
#include "types/specialize.hpp"
#include "elaboration/context.hpp"

#include <algorithm>

namespace vulir {
namespace {
using Names = std::unordered_map<string, string>;

bool sameHeaderType(const VulStaticBundle &first, const VulStaticBundle &second) {
    if (first.is_alias != second.is_alias || first.members.size() != second.members.size() ||
        first.enum_members.size() != second.enum_members.size())
        return false;

    for (size_t i = 0; i < first.members.size(); ++i) {
        const auto &left = first.members[i];
        const auto &right = second.members[i];
        if (left.name != right.name || left.type != right.type || left.dims != right.dims)
            return false;
    }

    uint64_t next_value = 0;
    for (size_t i = 0; i < first.enum_members.size(); ++i) {
        const auto &left = first.enum_members[i];
        const auto &right = second.enum_members[i];
        const auto left_value = left.has_value ? static_cast<uint64_t>(left.value) : next_value;
        const auto right_value = right.has_value ? static_cast<uint64_t>(right.value) : next_value;
        if (left.name != right.name || left_value != right_value)
            return false;
        next_value = left_value + 1;
    }
    return true;
}

void bindConstant(VulStaticProject &project, const Node &node) {
    const auto &name = node.attrs.at("name");
    auto [value, boolean] = vulgeneric::evaluateHeaderConstant(
        node.attrs.at("value"), project.global_configlib, project.global_booleans);
    const auto [existing, inserted] = project.global_configlib.emplace(name, value);
    if (!inserted && (existing->second != value || project.global_booleans.contains(name) != boolean))
        throw VulException("Conflicting global header constant '" + name +
                           "': component value " + std::to_string(existing->second) +
                           ", project value " + std::to_string(value));
    if (boolean) project.global_booleans.insert(name);
}

void bindType(VulStaticProject &project, const Node &node) {
    auto type = staticalizeBundle(node, project.global_configlib);
    auto existing = std::ranges::find(project.global_bundlelib, type.name, &VulStaticBundle::name);
    if (existing == project.global_bundlelib.end())
        project.global_bundlelib.push_back(std::move(type));
    else if (!sameHeaderType(*existing, type))
        throw VulException("Conflicting global header type '" + type.name +
                           "': component and project definitions differ");
}

// Declarations in one scope must be unique. A project can restate an
// imported symbol only if its kind and evaluated value or layout agree.
void bindHeader(VulStaticProject &project, UnitView input, Names *project_names) {
    auto &scope = project_names ? *project_names : project.global_names;
    const auto &source = input.source();
    VulErrorContextGuard binding("binding " + input.unit.id + " " + source.file);
    optional<Declaration> helper;
    for (const auto &node : input.unit.decls) {
        VulErrorContextGuard guard("VULIR " + node.id);
        if (node.kind == "helper") {
            // Keep the last helper block of each unit, as in module binding.
            helper = lowerBody(node, source);
            checkNestedDeclarations(*helper, source.file);
            continue;
        }
        const auto &name = node.attrs.at("name");
        const string kind(byName(node.kind).spelling);
        if (name.starts_with("__vul_")) throw VulException("Reserved generator name: " + name);
        auto [prior, unique] = scope.emplace(name, kind);
        if (!unique)
            throw VulException("Global header name redefinition: '" + name +
                               "' was already defined as " + prior->second + ", cannot redefine as " + kind);
        if (project_names) {
            auto [other, inserted] = project.global_names.emplace(name, kind);
            if (!inserted && other->second != kind)
                throw VulException("Conflicting global header symbol '" + name +
                                   "': component defines " + other->second + ", project defines " + kind);
        }
        if (node.kind == "config") bindConstant(project, node);
    }
    // Types can refer to constants declared later in the same header.
    for (const auto &node : input.unit.decls) {
        if (node.kind == "config" || node.kind == "helper") continue;
        VulErrorContextGuard guard("VULIR " + node.id);
        bindType(project, node);
    }
    if (helper) {
        const auto locations = bodyDebugLocs(source.file, *helper);
        project.global_helper_codes.insert(project.global_helper_codes.end(), helper->body.begin(), helper->body.end());
        project.global_helper_debug.insert(project.global_helper_debug.end(), locations.begin(), locations.end());
    }
}
} // namespace

void bindComponentHeader(VulStaticProject &project, UnitView input) {
    bindHeader(project, input, nullptr);
}

void bindHeaders(VulStaticProject &project, const Design &design) {
    Names local;
    for (auto index : headerOrder(design.document))
        bindHeader(project, {design.document.units.at(index), design.environment}, &local);
}
} // namespace vulir
