#include "layout.hpp"
#include "type.h"
#include "specialize.hpp"

#include <optional>

namespace vulgeneric {
namespace {
const VulStaticBundle *findBundle(const string &name, const VulStaticBundleLib &bundles) {
    for (const auto &bundle : bundles)
        if (bundle.name == name) return &bundle;
    return nullptr;
}

// A named array still needs a spelling for C++ emission. Use the first
// matching declaration, preserving both dimension order and the nominal
// element type. A matrix of rows and the equivalent two-dimensional
// alias have the same shape; transposing either is a different type.
class ArrayAliases {
    using Shape = pair<string, vector<ConfigRealValue>>;
    unordered_map<string, const VulStaticBundleMember *> targets;
    map<string, Shape> shapes;
    map<Shape, string> representatives;
    std::set<string> visiting;

    const Shape &shape(const string &name) {
        if (auto found = shapes.find(name); found != shapes.end()) return found->second;
        if (!visiting.insert(name).second) throw VulException("E_CYCLE: recursive type alias " + name);
        const auto &member = *targets.at(name);
        Shape result{member.type.toString(), member.dims};
        if (targets.contains(result.first)) {
            const auto &inner = shape(result.first);
            result.first = inner.first;
            result.second.insert(result.second.end(), inner.second.begin(), inner.second.end());
        }
        visiting.erase(name);
        return shapes.emplace(name, std::move(result)).first->second;
    }

public:
    explicit ArrayAliases(const VulStaticBundleLib &bundles) {
        for (const auto &bundle : bundles)
            if (bundle.is_alias) targets.emplace(bundle.name, &bundle.members.at(0));
    }

    const string &canonical(const string &name) {
        return representatives.try_emplace(shape(name), name).first->second;
    }
};

} // namespace

const PackedType &PackedLayout::type(const VulStaticTypeSignature &signature) {
    const auto name = signature.toString();
    if (auto it = descriptors.find(name); it != descriptors.end()) return it->second;
    if (!visiting.insert(name).second) throw VulException("E_CYCLE: recursive packed type " + name);
    PackedType item;
    item.name = name;
    const auto *bundle = findBundle(name, bundles);
    if (!bundle || !bundle->enum_members.empty()) {
        if (signature.uint_length > UINT32_MAX || signature.uint_length < 0 ||
            (signature.type == "Int" && !signature.uint_length))
            throw VulException("E_CONSTRAINT: invalid packed width for " + name);
        if (!bundle && !signature.uint_length && !isBasicVulType(name))
            throw VulException("E_BIND: unknown hardware type '" + name + "'");
        // Share primitive and enum encodings with the actual port packer.
        vector<FlatField> leaf;
        flatten_type_signature(signature, bundles, "", item.width, leaf);
        if (bundle) {
            item.kind = "enum";
            uint64_t next = 0;
            for (const auto &e : bundle->enum_members) {
                if (e.has_value) next = e.value;
                item.values.emplace_back(e.name, next++);
            }
        } else {
            item.kind = "integer";
            item.is_signed = !signature.uint_length && name != "bool" &&
                !name.starts_with("uint") && !name.starts_with("unsigned");
        }
    } else {
        item.kind = bundle->is_alias ? "alias" : "struct";
        for (const auto &field : bundle->members) {
            const auto &sub = type(field.type);
            uint32_t bits = sub.width;
            for (auto dim : field.dims) {
                if (dim <= 0 || uint64_t(dim) > UINT32_MAX / bits)
                    throw VulException("E_CONSTRAINT: invalid array shape in " + name + "." + field.name);
                bits *= dim;
            }
            if (bits > UINT32_MAX - item.width)
                throw VulException("E_CONSTRAINT: packed width overflows for " + name);
            item.fields.push_back({field.name, sub.name, item.width, bits, field.dims});
            item.width += bits;
            if (bundle->is_alias) item.is_signed = sub.is_signed;
        }
    }
    if (!item.width) throw VulException("E_BIND: empty type " + name);
    visiting.erase(name);
    return descriptors.emplace(name, std::move(item)).first->second;
}

VulStaticTypeSignature canonicalType(VulStaticTypeSignature type, const VulStaticBundleLib &bundles) {
    for (size_t i = 0; i <= bundles.size(); ++i) {
        if (type.uint_length) return type;
        const auto *alias = findBundle(type.type, bundles);
        if (!alias || !alias->is_alias) return type;
        if (!alias->members.at(0).dims.empty()) {
            ArrayAliases arrays(bundles);
            for (const auto &candidate : bundles) {
                if (!candidate.is_alias || candidate.members.at(0).dims.empty()) continue;
                const auto &name = arrays.canonical(candidate.name);
                if (candidate.name == type.type) return {name, 0};
            }
            return type;
        }
        type = alias->members.front().type;
    }
    throw VulException("E_CYCLE: recursive type alias " + type.type);
}

void canonicalizePorts(VulTempModule &module, const VulStaticBundleLib &globals) {
    map<string, string> aliases;
    std::optional<ArrayAliases> arrays;
    for (const auto &b : globals) {
        if (!b.is_alias) continue;
        if (b.members.at(0).dims.empty()) aliases[b.name] = b.members.front().type.toString();
        else {
            if (!arrays) arrays.emplace(globals);
            const auto &target = arrays->canonical(b.name);
            if (target != b.name) aliases[b.name] = target;
        }
    }
    for (const auto &b : module.bundles)
        if (b.is_alias && b.members.at(0).dims.empty())
            aliases[b.name] = b.members.front().type;
    auto resolve = [&](string &spelling) {
        size_t n = 0;
        while (aliases.contains(spelling)) {
            if (++n > aliases.size()) throw VulException("E_CYCLE: recursive type alias " + spelling);
            spelling = aliases.at(spelling);
        }
    };
    auto transaction = [&](auto &port) {
        for (auto &arg : port.args) resolve(arg.first);
        for (auto &ret : port.rets) resolve(ret.first);
    };
    for (auto &port : module.requests) transaction(port);
    for (auto &port : module.services) transaction(port);
    for (auto &use : module.child_service_uses) transaction(use.signature);
    for (auto &query : module.queries) resolve(query.ret_type);
    for (auto &use : module.child_query_uses) resolve(use.ret_type);
    for (auto &port : module.async_ports) resolve(port.type);
    for (auto &queue : module.async_queues) resolve(queue.type);
}
} // namespace vulgeneric
