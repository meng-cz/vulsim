#include "session.hpp"
#include "vulir/static/names.hpp"
#include "vulir/static/capture_bridge.hpp"
#include "project.h"
#include "component/package.hpp"
#include "elaboration/definition.hpp"
#include "type.h"
#include "component/generator_detail.hpp"
#include "cppparse/source.hpp"
#include <regex>

namespace vulcomponent {
namespace {
string method(const Json &meta, const string &name) {
    auto result = meta.contains("methods") ? meta.at("methods").value(name,name) : name;
    if (!isValidIdentifier(result)) throw VulException("E_INTERFACE: invalid method " + result);
    return result;
}

void append(string &list, const string &arg) {
    if (!list.empty()) list += ", ";
    list += arg;
}

void checkSummary(const Instance &m, Definition &def, const Json &summary) {
    if (!summary.is_object() || !summary.contains("calls") || !summary.at("calls").is_object() ||
        !summary.contains("combinational") || !summary.at("combinational").is_object())
        throw VulException("E_TIMING: external model requires calls and combinational summaries");
    if (def.body == BodyKind::CppModel && summary.value("state","") != "committed")
        throw VulException("E_TIMING: C++ model must declare committed state");
    auto known = [&](const string &port) {
        return m.requests.contains(port) || m.services.contains(port) || m.queries.contains(port);
    };
    std::set<string> covered;
    for (const auto &[source,targets] : summary.at("calls").items()) {
        if (!m.services.contains(source) && source != "tick")
            throw VulException("E_TIMING: unknown REQUEST caller " + source);
        if (def.external() && source == "tick" && targets == "*") {
            // Expand against the active interface only, including guarded REQUESTs.
            for (const auto &[name,_] : m.requests) {
                def.calls[source].push_back(name);
                covered.insert(name);
            }
            continue;
        }
        if (!targets.is_array()) throw VulException("E_TIMING: expected REQUEST list for " + source);
        for (const auto &name : targets.get<vector<string>>()) {
            if (!m.requests.contains(name)) throw VulException("E_TIMING: hidden REQUEST " + source + " -> " + name);
            if (m.requests.at(name).is_arrayed && def.body == BodyKind::CppModel)
                throw VulException("E_TIMING: use a VUL wrapper for array REQUEST " + name);
            def.calls[source].push_back(name);
            covered.insert(name);
        }
    }
    for (auto &[name,_] : m.requests)
        if (!covered.contains(name)) throw VulException("E_TIMING: no declared caller for REQUEST " + name);
    for (const auto &[output,inputs] : summary.at("combinational").items()) {
        if (!known(output) || !inputs.is_array()) throw VulException("E_TIMING: invalid dependency at " + output);
        for (auto &input : inputs.get<vector<string>>()) {
            if (!known(input)) throw VulException("E_TIMING: unknown dependency " + input + " -> " + output);
            def.combinational[output].push_back(input);
        }
    }
}

} // namespace

void bindExternal(Instance &m, Definition &def, const Json &request, const Selection &selected) {
    const auto &pkg = *selected.package;
    const auto &impl = selected.implementation;
    const auto &meta = impl.metadata->value;
    if (def.external()) {
        def.rtl_module = impl.rtl_module;
        def.pins = impl.ports;
        bindSVShapes(def,impl,request);
        if (pkg.legacy) def.rtl_parameters = m.bindings.parameters;
        def.legacy = pkg.legacy;
        validateSV(m,def,request,selected);
    } else {
        if (!m.async_ports.empty()) throw VulException("E_TIMING: use a VUL wrapper for model ASYNC ports");
        if (!meta.contains("class") || !isValidIdentifier(meta.at("class").get<string>()))
            throw VulException("E_INTERFACE: expected C++ model class");
    }
    const auto &timing = request.at("spec").at("timing");
    if (auto summary = meta.find("dependencies"); summary != meta.end())
        checkSummary(m,def,*summary);
    else if (timing.contains("dependencies"))
        checkSummary(m,def,timing.at("dependencies"));
    else if (def.body == BodyKind::CppModel || (!pkg.legacy && !m.requests.empty()))
        throw VulException("E_TIMING: external model missing dependencies for " + m.module_name);
    else if (pkg.legacy) {
        // Legacy SV had no summary. Use a conservative possible-call set for
        // cycle checking. Native simulations still derive their actual calls.
        for (auto &[src,_] : m.services)
            for (auto &[dst,_] : m.requests) def.calls[src].push_back(dst);
    }
}

void bindModel(Instance &m, const Definition &def, const Selection &selected, const vector<VulParameterSchema> &schema) {
    const auto &impl = selected.implementation;
    const auto &meta = impl.metadata->value;
    const auto &pkg = *selected.package;
    m.simulation_headers.push_back((pkg.outputPath()/impl.source).generic_string());
    auto model = meta.at("class").get<string>();
    if (!pkg.artifact_key.empty()) model = "::" + detail::modelScope(pkg) + "::" + model;
    auto &code = m.helper_codes;
    code.push_back("struct __vul_spec {\n");
    for (const auto *types : {&m.bindings.types,&m.bindings.exported_types})
        for (auto &[name,value] : *types) code.push_back("using " + name + " = " + value + ";\n");
    for (const auto *numbers : {&m.bindings.parameters,&m.local_consts})
        for (auto &[name,value] : *numbers)
            code.push_back("static constexpr " + string(m.bindings.booleans.contains(name) ? "bool " : "int64_t ") +
                           name + " = " + std::to_string(value) + ";\n");
    for (auto &item : schema)
        for (size_t i=0; i<item.options.size(); ++i)
            if (!m.local_consts.contains(item.options[i]))
                code.push_back("static constexpr int64_t " + item.options[i] + " = " + std::to_string(i) + ";\n");
    code.push_back("};\n" + model + "<__vul_spec> __vul_model{};\n");
    for (const string name : {"commit","reset"})
        code.push_back("void __vul_model_" + name + "() { __vul_model." + method(meta,name) + "(); }\n");
    // A model receives only the named callback capabilities of this source.
    auto call = [&](const string &name, string args) {
        if (auto it = def.calls.find(name); it != def.calls.end()) {
            for (const auto &request : it->second) {
                const auto &port = m.requests.at(request);
                append(args,"[this](" + port.signatureArgOnly() + ") { return this->" +
                            request + "(" + port.signatureArgNameList() + "); }");
            }
        }
        return "__vul_model." + method(meta,name) + "(" + args + ");\n";
    };
    for (auto &[name,p] : m.services) {
        auto &logic = m.serv_logic_blocks.at(name);
        string args = p.is_arrayed ? "IDX" : "";
        if (p.has_handshake) {
            auto ready = args;
            for (auto &arg : p.args) append(ready,arg.name);
            logic.cond_codelines = {"return static_cast<const decltype(__vul_model)&>(__vul_model)." +
                method(meta,name+"_ready") + "(" + ready + ");\n"};
        }
        if (!p.param_order.empty()) append(args,p.signatureArgNameList());
        if (meta.contains("arbitration") && meta.at("arbitration").value("port","") == name) {
            // Joint offers arrive as a single transaction so collection and
            // decision can see every channel before any response is observed.
            string inputs,outputs;
            for (auto &arg : p.args) append(inputs,arg.name);
            for (auto &ret : p.rets) append(outputs,ret.name);
            logic.codelines = {call("collect",inputs),call("decide",outputs)};
        } else logic.codelines = {call(name,args)};
    }
    for (auto &[name,logic] : m.query_logic_blocks) logic.codelines = {"return " + call(name,"")};
    if (def.calls.contains("tick") || (meta.contains("methods") && meta.at("methods").contains("tick")))
        m.tick_blocks.emplace_back().codelines = {call("tick","")};
}

void checkExternalNames(const VulStaticProject &project) {
    std::map<string,fs::path> names;
    auto declare = [&](const string &name,const fs::path &path) {
        auto [it,inserted] = names.emplace(name,path);
        if (!inserted && it->second != path)
            throw VulException("E_SYMBOL: Conflicting component RTL module " + name + " in " +
                               it->second.string() + " and " + path.string());
    };
    static const std::regex declaration(R"(\bmodule\s+(?:(?:automatic|static)\s+)?([A-Za-z_][A-Za-z0-9_$]*))");
    for (auto &[name,files] : project.used_components) {
        const auto &pkg = *project.components.at(name);
        for (const auto &file : files.sources) {
            if (file.extension() != ".sv") continue;
            auto path = pkg.root / file;
            string source;
            for (auto &line : cppparse::stripComments(cppparse::readFileLines(path.string())).lines)
                source += line + "\n";
            for (std::sregex_iterator i(source.begin(),source.end(),declaration), end; i != end; ++i)
                declare((*i)[1],path);
        }
    }
    if (!project.top_module_instance) return;
    // Register all legacy entry names before comparing generated names.
    const auto nodes = vulir::statics::preorder(project);
    for (const auto &node : nodes) {
        if (!node->definition->external()) continue;
        const auto selected = project.selection(*node);
        const auto &impl = selected->implementation;
        auto file = selected->package->root / impl.source;
        if (!names.contains(impl.rtl_module) && !selected->package->legacy)
            throw VulException("E_INTERFACE: missing SV module " + impl.rtl_module + " in " + file.string());
        declare(impl.rtl_module,file);
    }
    if (names.empty()) return;
    auto check = [&](const Instance &m, const string &name) {
        if (auto conflict = names.find(name); conflict != names.end())
            throw VulException("E_SYMBOL: Generated RTL name conflicts with component module at " +
                               m.concatInstancePath("::") + " in " + conflict->second.string());
    };

    // The first member of each canonical path always gets the unsuffixed
    // spelling. Only a possible suffix collision requires the static planner.
    bool possible = false;
    std::set<vector<string>> seen;
    for (const auto &node : nodes) {
        const bool first = seen.emplace(node->normalizedInstancePath()).second;
        if (node->definition->external()) continue;
        const auto base = node->definitionBase();
        if (first) check(*node, base);
        else {
            const auto prefix = base + vulir::statics::variantPrefix;
            auto it = names.lower_bound(prefix);
            possible |= it != names.end() && it->first.starts_with(prefix);
        }
    }
    if (!possible) return;

    // File IDs are one-to-one with logical output paths. No staging, file reads
    // or separate variant-equivalence rules are needed during analysis.
    Json doc{{"target",{{"route","rtl"}}},{"instances",Json(nodes.size(),Json::object())}};
    auto &rows = doc.at("instances");
    for (size_t i = 0; i < nodes.size(); ++i) {
        auto &assets = rows[i]["assets"] = Json::object();
        for (const auto &rom : nodes[i]->roms) assets[rom.slot] = rom.resource->output;
    }
    vulir::statics::captureDefinitions(doc, project, nodes);
    vulir::statics::captureTree(doc, project, nodes);
    for (size_t i = 0; i < nodes.size(); ++i) {
        const auto variant = rows[i].at("variant").get<uint32_t>();
        if (variant && !nodes[i]->definition->external())
            check(*nodes[i], vulir::statics::variantName(nodes[i]->definitionBase(), variant));
    }
}
} // namespace vulcomponent
