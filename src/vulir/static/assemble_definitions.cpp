#include "definitions.hpp"
#include "module/definition.hpp"

namespace vulir::statics {
using namespace defs;
namespace {
using vulcomponent::BodyKind;
using vulcomponent::Definition;

VulStaticConfigLib assembleConfig(const Json &values) {
    VulStaticConfigLib config;
    for (auto &[name,n] : values.items()) config[name] = std::stoll(str(n));
    return config;
}

template<class Owner>
void assemblePorts(const Reader &r, const Json &ports, Owner &m) {
    for (const auto &value : ports) {
        string name = value.at("name"), kind = value.at("kind");
        if (kind == "query")
            m.queries[name] = {name,r.sig(value.at("result")),value.at("debug")};
        else if (kind == "request" || kind == "service") {
            VulStaticReqServ &p = kind == "service" ? m.services[name] : m.requests[name];
            p.name = name;
            p.has_handshake = value.at("handshake");
            p.port_dims = value.at("dims").get<Dims>();
            p.is_arrayed = !p.port_dims.empty();
            p.array_size = count(value.at("dims"),"");
            for (const auto &f : value.at("fields")) {
                bool arg = f.at("role") == "arg";
                auto &fields = arg ? p.args : p.rets;
                p.param_order.push_back({arg ? VulReqServParamKind::Arg : VulReqServParamKind::Resp,fields.size()});
                fields.push_back({str(f.at("name")),r.sig(f.at("type"))});
            }
        } else if constexpr (std::is_same_v<Owner,Instance>)
            m.async_ports[name] = {kind == "enq",r.sig(value.at("element")),value.at("lanes"),
                                   value.value("localQueue","")};
    }
}

shared_ptr<Definition> assembleImplementation(const Json &impl, uint32_t id) {
    auto result = std::make_shared<Definition>();
    result->id = {id};
    result->spec = {id};
    if (impl.at("kind") == "native") return result;
    using Deps = map<string,vector<string>>;
    result->calls = impl.at("dependencies").at("calls").get<Deps>();
    result->combinational = impl.at("dependencies").at("combinational").get<Deps>();
    if (impl.at("kind") == "cppModel") {
        result->body = BodyKind::CppModel;
        return result;
    }
    result->body = BodyKind::ExternalSV;
    result->legacy = impl.at("legacy");
    result->rtl_module = str(impl.at("module"));
    result->rtl_parameters = assembleConfig(impl.at("parameters"));
    for (const auto &p : impl.at("pins")) {
        string physical = p.at("physical");
        if (p.at("kind") == "active") {
            const string logical = p.at("logical");
            if (physical != logical) result->pins[logical] = physical;
        } else if (p.at("kind") == "tie") result->pins[physical] = p.at("value") == true ? "1'b1" : "1'b0";
        else result->inactive_pins[physical] = {p.at("input"),p.at("array")};
    }
    return result;
}

} // namespace

void assembleDefinitions(const StaticProject &model, VulEmissionProject &project, const Nodes &nodes) {
    Reader r{model.records()};
    r.scope(model.globals(),project.global_bundlelib,project.global_configlib,project.global_booleans,
            project.global_helper_codes);
    vector<shared_ptr<Definition>> definitions;
    for (const auto &d : model.definitions())
        definitions.push_back(assembleImplementation(d.at("implementation"),definitions.size()));
    for (size_t i = 0; i < nodes.size(); ++i) {
        const auto id = model.instances().row({uint32_t(i)}).definition();
        const auto &d = model.definitions().at(id);
        auto &m = *nodes[i];
        m.module_name = str(d.at("module"));
        m.definition = definitions.at(id.index);
        r.bindings(d.at("bindings"),m.bindings);
        r.scope(d.at("scope"),m.local_bundles,m.local_consts,m.bindings.booleans,m.helper_codes);
        m.connection_config = assembleConfig(d.at("connectionConfig"));
        assemblePorts(r,d.at("ports"),m);
        for (const auto &slot : d.at("childSlots")) {
            auto &decl = m.instances[str(slot.at("name"))];
            decl.name = str(slot.at("name"));
            decl.module_name = str(slot.at("module"));
            decl.array_dims = slot.at("dims").get<Dims>();
        }
        if (!m.definition->external())
            assembleLogic(r,d.at("implementation").at("logic"),m,project.global_bundlelib);
    }
    if (auto driver = model.driver()) assemblePorts(r,driver->at("ports"),project.test_harness);
}
} // namespace vulir::statics
