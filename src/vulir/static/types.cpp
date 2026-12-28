#include "capture_definitions.hpp"
#include "type.h"
#include <bit>

namespace vulir::statics::defs {
namespace {
Json number(int64_t n, bool isBool) {
    if (isBool) return {{"kind", "bool"}, {"value", bool(n)}};
    return {{"kind", "int"}, {"value", std::to_string(n)}};
}
} // namespace

string Writer::ref(const VulStaticTypeSignature &sig) {
    const string name = sig.toString();
    if (auto it = references.find(name); it != references.end()) return it->second;
    const auto &packed = layout.type(sig);
    Json item = {{"name", name}, {"bits", packed.width}, {"signed", packed.is_signed}};
    if (packed.kind == "integer") {
        item["kind"] = sig.uint_length ? "int" : "scalar";
    } else {
        item["kind"] = packed.kind;
        const auto &bundle = *std::ranges::find(bundles, name, &VulStaticBundle::name);
        if (bundle.is_alias) {
            const auto &m = bundle.members.front();
            item["base"] = ref(m.type);
            item["dims"] = m.dims;
        } else if (packed.kind == "enum") {
            auto &items = item["items"] = Json::array();
            for (size_t i = 0; i < bundle.enum_members.size(); ++i) {
                const auto &m = bundle.enum_members[i];
                items.push_back({{"name",m.name}, {"explicit",m.has_value},
                                 {"value",std::to_string(int64_t(packed.values[i].second))}});
            }
        } else {
            auto &members = item["members"] = Json::array();
            for (size_t i = 0; i < bundle.members.size(); ++i) {
                const auto &m = bundle.members[i];
                members.push_back({{"name",m.name}, {"type",ref(m.type)}, {"dims",m.dims},
                                   {"bitOffset",packed.fields[i].offset}});
            }
        }
    }
    auto [it, added] = table.ids.try_emplace(item.dump(), "T" + std::to_string(table.types.size()));
    if (added) table.types.push_back(std::move(item));
    return references[name] = it->second;
}

Json Writer::scope(const VulStaticBundleLib &decls, const VulStaticConfigLib &constants,
                   const std::set<string> &booleans, const vector<string> &helpers) {
    Json values = Json::object(), types = Json::array();
    for (const auto &[name, n] : constants) values[name] = number(n, booleans.contains(name));
    for (const auto &decl : decls) types.push_back(ref({decl.name,0}));
    return {{"constants",values}, {"types",types}, {"helpers",captureBlock(helpers)}};
}

Json Writer::bindings(const VulBindings &b) {
    std::map<pair<string,string>,Json> values;
    auto numbers = [&](const string &role, const auto &entries) {
        for (const auto &[name,n] : entries) values[{role,name}] = number(n,b.booleans.contains(name));
    };
    numbers("parameter",b.parameters);
    numbers("derived",b.derived);
    numbers("export",b.exported_values);
    for (auto &[name,v] : b.options) values[{"parameter",name}] = {{"kind","option"},{"value",v}};
    for (auto *list : {&b.types,&b.exported_types})
        for (auto &[name,v] : *list)
            values[{list == &b.types ? "parameter" : "export",name}] = {{"kind","type"},{"type",v}};
    Json result = Json::array();
    for (auto &[key,v] : values) {
        if (v.at("kind") == "type") {
            // Bindings carry final spellings, including the evaluated width of Int<N>.
            const string name = v.at("type");
            v["type"] = ref(name.starts_with("Int<") ? VulStaticTypeSignature{"Int",std::stoll(name.substr(4))}
                                                     : VulStaticTypeSignature{name,0});
        }
        result.push_back({{"name",key.second},{"role",key.first},{"value",v}});
    }
    return result;
}
} // namespace vulir::statics::defs
