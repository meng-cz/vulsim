#include "definitions.hpp"
#include "type.h"
#include <bit>

namespace vulir::statics::defs {
VulStaticTypeSignature Reader::sig(const Json &id) const {
    const auto &t = type(id);
    if (t.at("kind") == "int") return {"Int",t.at("bits")};
    return {str(t.at("name")),0};
}

void Reader::scope(const Json &scope, VulStaticBundleLib &decls, VulStaticConfigLib &constants,
                   std::set<string> &booleans, vector<string> &helpers) const {
    helpers = assembleBlock(scope.at("helpers"));
    for (auto &[name,n] : scope.at("constants").items()) {
        constants[name] = numeric(n);
        if (n.at("kind") == "bool") booleans.insert(name);
    }
    for (const auto &id : scope.at("types")) {
        const auto &t = type(id);
        auto &b = decls.emplace_back();
        b.name = str(t.at("name"));
        b.is_alias = t.at("kind") == "alias";
        if (b.is_alias) b.members.push_back({"target",sig(t.at("base")),t.at("dims").get<Dims>()});
        else if (t.at("kind") == "enum") {
            for (const auto &e : t.at("items"))
                b.enum_members.push_back({str(e.at("name")),std::stoll(str(e.at("value"))),e.at("explicit")});
        } else {
            for (const auto &m : t.at("members"))
                b.members.push_back({str(m.at("name")),sig(m.at("type")),m.at("dims").get<Dims>()});
        }
    }
}

void Reader::bindings(const Json &bindings, VulBindings &b) const {
    for (const auto &item : bindings) {
        const string name = item.at("name"), role = item.at("role");
        const auto &v = item.at("value");
        if (v.at("kind") == "type") {
            (role == "export" ? b.exported_types : b.types)[name] = sig(v.at("type")).toString();
        } else if (v.at("kind") == "option") b.options[name] = str(v.at("value"));
        else {
            auto &values = role == "export" ? b.exported_values : role == "derived" ? b.derived : b.parameters;
            values[name] = numeric(v);
            if (v.at("kind") == "bool") b.booleans.insert(name);
        }
    }
}
} // namespace vulir::statics::defs
