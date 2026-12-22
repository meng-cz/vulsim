#include "session.hpp"
#include "types/layout.hpp"
#include "vulcpp/module_parser.hpp"
#include <algorithm>

namespace vulcomponent {
namespace {

Json typeJson(const vulgeneric::PackedType &d) {
    Json result = {{"name",d.name}, {"kind",d.kind}, {"signed",d.is_signed}, {"width",d.width}};
    if (d.kind == "alias") {
        result["element"] = d.fields.at(0).type;
        result["dimensions"] = d.fields.at(0).dimensions;
    } else {
        for (const auto &f : d.fields)
            result["fields"].push_back({{"name",f.name}, {"type",f.type}, {"offset",f.offset},
                                        {"width",f.width}, {"dimensions",f.dimensions}});
        for (const auto &[name,value] : d.values)
            result["values"].push_back({{"name",name},{"value",value}});
    }
    return result;
}

// Timing declarations are part of the public contract. Range checks do not
// prove behavior. Keep declaration, static evidence and trace evidence separate.
void timingContract(Json &request, Json &spec, const Package *pkg) {
    auto &timing = spec["timing"];
    if (pkg && pkg->metadata) timing = pkg->metadata->value.value("timing",Json::object());
    if (!timing.is_object()) throw VulException("E_TIMING: timing must be an object");
    auto &status = request["timing_evidence"] = Json::object();
    for (const auto *field : {"accept","latency","ii","capacity","ordering","stall","backpressure",
                              "query","bypass","reset","flush","gating","dependencies"})
        status[field] = "unknown";
    for (auto &[field,value] : timing.items()) status[field] = "declared";
    auto check = [&](const string &key, Json &expr, int minimum) {
        if (expr == "unknown") return;
        if (expr.is_string()) {
            const string text = expr;
            if (text.find("target.") != string::npos)
                throw VulException("E_TIMING: target-dependent public timing " + text);
            try {
                expr = providerValue(text,{},request);
            } catch (const std::exception &e) {
                throw VulException("Cannot evaluate " + text + ": " + e.what() + " (E_TIMING: " + key + ")");
            }
        }
        if (!expr.is_number_integer() || expr.get<int64_t>() < minimum)
            throw VulException("E_TIMING: " + key + " expected integer >= " + std::to_string(minimum) +
                               ", got " + expr.dump());
        status[key] = "range_checked";
    };
    for (const auto *key : {"ii","capacity"})
        if (timing.contains(key)) check(key,timing[key],1);
    if (timing.contains("latency") && timing["latency"] != "unknown") {
        auto &latency = timing["latency"];
        if (!latency.is_object())
            throw VulException("E_TIMING: latency expects input->output pairs");
        for (auto &[pair,expr] : latency.items()) {
            auto arrow = pair.find("->");
            if (!arrow || arrow == string::npos || arrow+2 == pair.size())
                throw VulException("E_TIMING: malformed latency pair " + pair);
            check("latency." + pair,expr,0);
        }
    }
}

template<class Ports, class F>
Json ordered(const Ports &ports, F make) {
    Json result = Json::array();
    vector<string> names;
    for (auto &[name,_] : ports) names.push_back(name);
    std::sort(names.begin(), names.end());
    for (auto &name : names) result.push_back(make(ports.at(name)));
    return result;
}
}

Json parameterSchema(const fs::path &file) {
    auto result = Json::array();
    for (auto &p : scanParameterSchema(file.string()))
        result.push_back({{"name",p.name},{"kind",p.kind},{"default",p.default_value},
                          {"required",p.default_value.empty()},{"options",p.options}});
    return result;
}

Json describeInterface(const Instance &m, const VulStaticBundleLib &globals, const Package *pkg) {
    auto bundles = mergeStaticBundleLibs(globals, m.local_bundles);
    vulgeneric::PackedLayout layout(bundles);
    Json request = {{"parameters",m.local_parameters},{"types",Json::object()},
                    {"options",m.bindings.options},{"derived",m.bindings.derived}};
    auto &params = request["parameters"];
    for (auto &[name,_] : m.bindings.options) params.erase(name);
    for (auto &[name,type] : m.bindings.types)
        request["types"][name] = typeJson(layout.type(parseTypeSignature(type, m.connection_config)));
    Json exports = {{"types",Json::object()},{"values",m.bindings.exported_values}};
    for (const auto &name : m.bindings.booleans) {
        if (m.local_parameters.contains(name)) params[name] = bool(m.local_parameters.at(name));
        if (m.bindings.derived.contains(name)) request["derived"][name] = bool(m.bindings.derived.at(name));
        if (m.bindings.exported_values.contains(name)) exports["values"][name] = bool(m.bindings.exported_values.at(name));
    }
    for (const auto &[name,type] : m.bindings.exported_types)
        exports["types"][name] = typeJson(layout.type(parseTypeSignature(type, m.connection_config)));
    request["exports"] = exports;
    auto port = [&](const VulStaticReqServ &p) {
        Json args = Json::array();
        for (const auto &item : p.param_order) {
            bool input = item.kind == VulReqServParamKind::Arg;
            const auto &a = (input ? p.args : p.rets).at(item.index);
            args.push_back({{"name",a.name},{"type",a.type.toString()},
                {"width",layout.type(a.type).width},{"direction",input ? "ARG" : "RESP"}});
        }
        return Json{{"name",p.name},{"handshake",p.has_handshake},{"dimensions",p.port_dims},{"arguments",args}};
    };
    Json spec = {{"requests",ordered(m.requests,port)}, {"services",ordered(m.services,port)},
                 {"queries",ordered(m.queries,[&](const auto &q) {
                     return Json{{"name",q.name},{"type",q.ret_type.toString()},
                                 {"width",layout.type(q.ret_type).width},{"debug",q.debug}};
                 })}, {"exports", exports}, {"timing",Json::object()},
                 {"async_ports",Json::array()}, {"incomplete",Json::array()}};
    for (auto &service : spec["services"]) {
        auto it = m.serv_logic_blocks.find(service["name"].get<string>());
        if (it != m.serv_logic_blocks.end() && it->second.with_priority)
            service["priority"] = it->second.priority;
    }
    timingContract(request,spec,pkg);
    for (const auto &[name,p] : m.async_ports) {
        if (!p.queue.empty()) continue;
        Json pin = {{"name",name},{"direction",p.enq?"enq":"deq"},{"width",p.width},{"type",p.type.toString()}};
        if (p.type.type.empty()) spec["incomplete"].push_back(name + ".type");
        else pin["element_width"] = layout.type(p.type).width;
        if (!p.width) spec["incomplete"].push_back(name + ".width");
        spec["async_ports"].push_back(pin);
    }
    request["spec"] = std::move(spec);
    auto &table = request["type_table"] = Json::object();
    for (const auto &[name,type] : layout.types()) table[name] = typeJson(type);
    return request;
}
} // namespace vulcomponent
