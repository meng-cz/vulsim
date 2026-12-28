#include "capture_definitions.hpp"
#include "capture_bridge.hpp"
#include "module/definition.hpp"

namespace vulir::statics {
using namespace defs;
namespace {
using vulcomponent::BodyKind;
using vulcomponent::Definition;

Json captureConfig(const VulStaticConfigLib &values) {
    Json out = Json::object();
    for (const auto &[name,n] : values) out[name] = std::to_string(n);
    return out;
}

template<class Owner>
Json capturePorts(Writer &writer, const Owner &m) {
    std::map<string,string> kinds;
    for (const auto &[name,p] : m.requests) kinds[name] = "request";
    for (const auto &[name,p] : m.services) kinds[name] = "service";
    for (const auto &[name,p] : m.queries) kinds[name] = "query";
    if constexpr (std::is_same_v<Owner,Instance>)
        for (const auto &[name,p] : m.async_ports) kinds[name] = p.enq ? "enq" : "deq";
    Json ports = Json::array();
    for (const auto &[name,kind] : kinds) {
        Json value = {{"name",name},{"kind",kind}};
        if (kind == "query") {
            const auto &q = m.queries.at(name);
            value["result"] = writer.ref(q.ret_type);
            value["debug"] = q.debug;
        } else if (kind == "request" || kind == "service") {
            const VulStaticReqServ &p = kind == "service" ? m.services.at(name) : m.requests.at(name);
            value["dims"] = p.port_dims;
            value["handshake"] = p.has_handshake;
            auto &fields = value["fields"] = Json::array();
            for (const auto &param : p.param_order) {
                bool arg = param.kind == VulReqServParamKind::Arg;
                const auto &field = (arg ? p.args : p.rets).at(param.index);
                fields.push_back({{"role",arg ? "arg" : "resp"},{"name",field.name},{"type",writer.ref(field.type)}});
            }
        } else if constexpr (std::is_same_v<Owner,Instance>) {
            const auto &p = m.async_ports.at(name);
            value["element"] = writer.ref(p.type);
            value["lanes"] = p.width;
            if (!p.queue.empty()) value["localQueue"] = p.queue;
        }
        ports.push_back(std::move(value));
    }
    return ports;
}

Json captureImplementation(Writer &w, const Instance &m, bool sim, const Json &ports, const Json &types) {
    const auto &def = *m.definition;
    if (def.body == BodyKind::NativeVul) return {{"kind","native"},{"logic",captureLogic(w,m,sim)}};
    Json deps = {{"calls",def.calls},{"combinational",def.combinational}};
    if (def.body == BodyKind::CppModel) {
        deps["state"] = "committed";
        require(!m.simulation_headers.empty(),"/definitions","Missing model entry");
        return {{"kind","cppModel"},{"logic",captureLogic(w,m,sim)},{"entry",m.simulation_headers.back()},
                {"dependencies",deps}};
    }
    Json pins = Json::array();
    for (const auto &shape : activePins(ports,types)) {
        const string name = shape.at("name");
        pins.push_back({{"kind","active"},{"logical",name},{"physical",def.pins.contains(name) ? def.pins.at(name) : name},
                        {"input",shape.at("input")},{"bits",shape.at("width")},{"count",shape.at("count")}});
    }
    for (const auto &[pin,mapping] : def.pins)
        if (mapping == "1'b0" || mapping == "1'b1")
            pins.push_back({{"kind","tie"},{"physical",pin},{"value",mapping == "1'b1"}});
    for (const auto &[pin,shape] : def.inactive_pins)
        pins.push_back({{"kind","inactive"},{"physical",pin},{"input",shape.input},{"array",shape.array}});
    bool legacy = m.component ? m.component->package->legacy : def.legacy;
    return {{"kind","externalSV"},{"module",def.rtl_module},{"legacy",legacy},{"pins",pins},
            {"parameters",captureConfig(def.rtl_parameters)},{"dependencies",deps}};
}
} // namespace

void captureDefinitions(Json &root, const VulStaticProject &project, const Nodes &nodes) {
    bool sim = root.at("target").at("route") == "sim";
    TypeTable table{root["types"] = Json::array(),{}};
    Writer globals(table,project.global_bundlelib);
    root["globals"] = globals.scope(project.global_bundlelib,project.global_configlib,project.global_booleans,
                                    project.global_helper_codes);
    auto &definitions = root["definitions"] = Json::array();
    std::map<pair<string,string>,string> ids;
    for (size_t i = 0; i < nodes.size(); ++i) {
        const auto &m = *nodes[i];
        Writer w(table,project.global_bundlelib,m.local_bundles);
        Json d = {{"module",m.module_name},{"bindings",w.bindings(m.bindings)},
                  {"scope",w.scope(m.local_bundles,m.local_consts,m.bindings.booleans,m.helper_codes)},
                  {"connectionConfig",captureConfig(m.connection_config)},{"ports",capturePorts(w,m)}};
        auto &slots = d["childSlots"] = Json::array();
        for (const auto &[name,s] : m.instances)
            slots.push_back({{"name",name},{"module",s.module_name},{"dims",s.array_dims}});
        std::sort(slots.begin(),slots.end(),[](const Json &a,const Json &b) { return a.at("name") < b.at("name"); });
        d["implementation"] = captureImplementation(w,m,sim,d.at("ports"),table.types);
        // File owners are filled after D assignment. Include the associated
        // compilation unit's logical directory in the comparison here.
        const string unit = m.component ? m.component->package->outputPath().generic_string() : "";
        auto [it,fresh] = ids.try_emplace(std::make_pair(unit,d.dump()),"D" + std::to_string(definitions.size()));
        if (fresh) definitions.push_back(std::move(d));
        root.at("instances").at(i)["definition"] = it->second;
    }
    if (root.contains("driver")) root.at("driver")["ports"] = capturePorts(globals,project.test_harness);
}
} // namespace vulir::statics
