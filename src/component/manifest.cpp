#include "generator_detail.hpp"
#include "manifest_schema.hpp"
#include "errormsg.hpp"

#include <algorithm>
#include <numeric>

namespace vulcomponent::detail {
namespace {
using std::string;

// Keep the IDE and the compiler's accepted keys together. Only project the
// field vocabulary here. The component loader validates expressions, resource
// roles, required keys and version-specific invariants with its native errors.
using Sections = std::vector<const Json *>;

size_t distance(const string &key, const string &candidate) {
    std::vector<size_t> costs(candidate.size()+1);
    std::iota(costs.begin(),costs.end(),0);
    for (auto ch : key) {
        size_t diagonal = costs.front()++;
        for (size_t i = 1; i <= candidate.size(); ++i) {
            size_t old = costs[i];
            costs[i] = std::min({diagonal + (ch != candidate[i-1]), old+1, costs[i-1]+1});
            diagonal = old;
        }
    }
    return costs.back();
}

void fields(const Json &obj, const string &path, const Sections &sections, bool legacy = false) {
    if (!obj.is_object()) return;
    for (auto &[key,value] : obj.items()) {
        bool accepted = false;
        for (auto section : sections) {
            if (key.starts_with("x-") && section->contains("patternProperties")) {
                accepted = true;
                break;
            }
            const auto &props = section->at("properties");
            if (!props.contains(key)) continue;
            auto type = props.at(key).find("type");
            if (type == props.at(key).end() || !type->is_string()) { accepted = true; continue; }
            const auto &expected = *type;
            if (expected == "boolean" && !value.is_boolean())
                throw VulException("E_PROVIDER: manifest.json " + path + "." + key + " expects a boolean");
            if (expected == "object" && !value.is_object())
                throw VulException("E_PROVIDER: manifest.json " + path + "." + key + " expects an object");
            accepted = true;
        }
        if (accepted) continue;
        string suggestion;
        size_t best = 3;
        for (auto section : sections) {
            for (auto &[name,_] : section->at("properties").items()) {
                if (key.size() > name.size()+2 || name.size() > key.size()+2) continue;
                auto edit = distance(key,name);
                if (edit < best) {
                    suggestion = name;
                    best = edit;
                }
            }
        }
        string error = legacy ? "Unknown component implementation field" : "unknown field";
        throw VulException("E_PROVIDER: manifest.json " + path + "." + key + ": " + error +
                           (suggestion.empty() ? "" : ", did you mean '" + suggestion + "'?"));
    }
}
} // namespace

void checkManifestFields(const Json &manifest) {
    static const auto schema = Json::parse(manifestSchema);
    const auto &defs = schema.at("$defs");
    const bool legacy = manifest.contains("simulation");
    fields(manifest,"$",{&schema,&schema.at(legacy ? "then" : "else")});
    if (manifest.contains("test")) {
        const auto &test = manifest.at("test");
        if (!test.is_string() || test.get_ref<const string &>().empty())
            throw VulException("E_PROVIDER: manifest.json $.test expects a relative .utb path");
        VulErrorContextGuard context("E_PROVIDER: manifest.json $.test");
        if (relativeFile(test.get_ref<const string &>()).extension() != ".utb")
            throw VulException("E_PROVIDER: manifest.json $.test expects a relative .utb path");
    }
    if (manifest.contains("timing")) {
        const auto &timing = manifest.at("timing");
        fields(timing,"$.timing",{&defs.at("timing")});
        if (timing.contains("dependencies"))
            fields(timing.at("dependencies"),"$.timing.dependencies",{&defs.at("summary")});
    }
    if (legacy) {
        for (const string side : {"simulation","rtl"}) {
            if (!manifest.contains(side)) continue;
            const auto &rules = manifest.at(side);
            const auto &section = defs.at(side == "simulation" ? "legacySim" : "legacyRTL");
            auto check = [&](const Json &item, const string &path) {
                fields(item,path,{&section},true);
                if (item.contains("when"))
                    for (auto &[idx,c] : item.at("when").items())
                        fields(c,path + ".when[" + idx + "]",{&defs.at("legacyCondition")});
            };
            if (rules.is_array()) {
                for (auto &[idx,item] : rules.items()) check(item,"$." + side + "[" + idx + "]");
            } else check(rules,"$." + side);
        }
        return;
    }
    if (manifest.contains("interface")) {
        const auto &iface = manifest.at("interface");
        fields(iface,"$.interface",{&defs.at("dynamic")});
        if (iface.contains("parameters")) {
            for (auto &[idx,item] : iface.at("parameters").items()) {
                auto path = "$.interface.parameters[" + idx + "]";
                fields(item,path,{&defs.at("parameter")});
                if (item.contains("options") && item.value("kind","") != "option")
                    throw VulException("E_ARG: " + path + ".options requires kind 'option'");
            }
        }
    }
    if (manifest.contains("dependencies"))
        for (auto &[alias,dep] : manifest.at("dependencies").items())
            fields(dep,"$.dependencies." + alias,{&defs.at("dependency")});
    if (!manifest.contains("implementations")) return;
    const auto &provider = defs.at("provider");
    for (auto &[idx,rule] : manifest.at("implementations").items()) {
        if (!rule.is_object()) continue;
        const auto path = "$.implementations[" + idx + "]";
        auto kind = rule.value("kind","");
        const auto &group = provider.at(kind == "generator" ? "then" : "else");
        Sections sections{&provider,&group};
        if (group.contains("allOf"))
            for (auto &cond : group.at("allOf"))
                if (cond.at("if").at("properties").at("kind").at("const") == kind)
                    sections.push_back(&cond.at("then"));
        fields(rule,path,sections);
        if (rule.contains("entry") && rule.contains("source"))
            throw VulException("E_PROVIDER: " + path + " specifies both entry and source");
        if (rule.contains("files"))
            for (auto &[i,file] : rule.at("files").items())
                fields(file,path + ".files[" + i + "]",{&defs.at("file")});
        if (rule.contains("port_shapes"))
            for (auto &[name,shape] : rule.at("port_shapes").items())
                fields(shape,path + ".port_shapes." + name,{&defs.at("portShape")});
        if (rule.contains("dependencies"))
            fields(rule.at("dependencies"),path + ".dependencies",{&defs.at("summary")});
        if (rule.contains("arbitration"))
            fields(rule.at("arbitration"),path + ".arbitration",{&defs.at("arbitration")});
    }
}
} // namespace vulcomponent::detail
