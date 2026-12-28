#pragma once

#include "bundlelib.h"
#include <set>
#include <unordered_map>

namespace vulgeneric {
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

} // namespace vulgeneric
