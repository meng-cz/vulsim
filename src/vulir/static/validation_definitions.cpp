#include "validation.hpp"
#include "pins.hpp"

namespace vulir::statics {
using namespace defs;
// Share the ABI expansion used by the ordinary SV checker. Only concrete
// dimensions and packed widths enter it, with no component or source lookup.
Json defs::activePins(const Json &ports, const Json &types) {
    Json spec;
    for (auto key : {"requests","services","queries","async_ports"}) spec[key] = Json::array();
    auto bits = [&](const Json &id) { return types.at(staticIndex<'T'>(id)).at("bits").get<uint32_t>(); };
    for (const auto &p : ports) {
        Json item = {{"name",p.at("name")}};
        if (p.contains("fields")) {
            item["dimensions"] = p.at("dims");
            item["handshake"] = p.at("handshake");
            auto &args = item["arguments"] = Json::array();
            for (const auto &f : p.at("fields"))
                args.push_back({{"name",f.at("name")},{"direction",f.at("role") == "arg" ? "ARG" : "RESP"},
                                {"width",bits(f.at("type"))}});
            spec[p.at("kind") == "service" ? "services" : "requests"].push_back(std::move(item));
        } else if (p.at("kind") == "query") {
            item["width"] = bits(p.at("result"));
            spec["queries"].push_back(std::move(item));
        } else if (!p.contains("localQueue")) {
            item["width"] = p.at("lanes");
            item["element_width"] = bits(p.at("element"));
            item["direction"] = p.at("kind");
            spec["async_ports"].push_back(std::move(item));
        }
    }
    return svPins(spec);
}

namespace {
Fields validatePorts(const Scope &scope, const Json &ports, const string &path, bool driver = false) {
    Fields result;
    for (auto &[i,p] : ports.items()) {
        string where = path + "/" + i;
        require(result.emplace(str(p.at("name")),&p).second,where + "/name","Duplicate port");
        if (p.at("kind") == "query") scope.resolve(p.at("result"),where + "/result");
        else if (p.contains("fields")) {
            count(p.at("dims"),where + "/dims");
            std::set<string> names;
            for (auto &[j,f] : p.at("fields").items()) {
                auto field = where + "/fields/" + j;
                require(names.insert(str(f.at("name"))).second,field + "/name","Duplicate field");
                scope.resolve(f.at("type"),field + "/type");
            }
        } else {
            require(!driver,where,"Unexpected asynchronous driver port");
            const auto &type = scope.resolve(p.at("element"),where + "/element");
            uint32_t lanes = p.at("lanes");
            require(lanes && lanes <= 255 && type.at("bits") <= UINT32_MAX / lanes,
                    where + "/lanes","Invalid asynchronous width");
        }
    }
    return result;
}

void validateExternal(const Json &impl, const Scope &scope, const Json &list, const Fields &ports,
                      const string &path, bool sim) {
    const bool model = impl.at("kind") == "cppModel";
    require(model == sim,path + "/kind","Implementation conflicts with target route");
    const auto &deps = impl.at("dependencies");
    const string dp = path + "/dependencies";
    std::set<string> covered;
    for (auto &[source,targets] : deps.at("calls").items()) {
        string where = dp + "/calls/" + source;
        require(source == "tick" || (ports.contains(source) && ports.at(source)->at("kind") == "service"),
                where,"Unknown request caller");
        for (auto &[i,target] : targets.items()) {
            const auto &name = str(target);
            require(ports.contains(name) && ports.at(name)->at("kind") == "request" &&
                    (!model || ports.at(name)->at("dims").empty()),where + "/" + i,"Invalid request target");
            covered.insert(name);
        }
    }
    for (auto &[name,p] : ports) {
        if (p->at("kind") == "request" && !impl.value("legacy",false))
            require(covered.contains(name),dp + "/calls","No caller for request " + name);
        if (model) require(!p->contains("lanes"),path,"Asynchronous C++ model port");
    }
    auto known = [&](const string &name) { return ports.contains(name) && !ports.at(name)->contains("lanes"); };
    for (auto &[output,inputs] : deps.at("combinational").items()) {
        string where = dp + "/combinational/" + output;
        require(known(output),where,"Unknown dependency output");
        for (auto &[i,input] : inputs.items()) require(known(str(input)),where + "/" + i,"Unknown dependency input");
    }
    if (model) {
        require(deps.value("state","") == "committed",dp + "/state","C++ model requires committed state");
        const auto &headers = impl.at("logic").at("headers");
        require(std::find(headers.begin(),headers.end(),impl.at("entry")) != headers.end(),
                path + "/entry","Model entry not included in headers");
        return;
    }
    auto expected = activePins(list,scope.types);
    Fields shapes;
    for (const auto &pin : expected) shapes.emplace(str(pin.at("name")),&pin);
    std::set<string> physical;
    for (auto &[i,p] : impl.at("pins").items()) {
        string where = path + "/pins/" + i;
        require(physical.insert(str(p.at("physical"))).second,where + "/physical","Repeated physical pin");
        if (p.at("kind") != "active") continue;
        const auto &logical = str(p.at("logical"));
        auto it = shapes.find(logical);
        require(it != shapes.end(),where + "/logical","Unknown or repeated logical pin");
        const auto &shape = *it->second;
        for (auto key : {"input","bits","count"})
            require(p.at(key) == shape.at(string(key) == "bits" ? "width" : key),where + "/" + key,"SV pin mismatch");
        shapes.erase(it);
    }
    require(shapes.empty(),path + "/pins","Incomplete SV interface");
}
} // namespace

void validateDefinitions(const Json &root) {
    const bool sim = root.at("target").at("route") == "sim";
    const auto &types = root.at("types");
    validateTypes(types);
    std::set<string> used;
    Scope globals{types,used,{}};
    globals.declare(root.at("globals"),"/globals");
    for (auto &[i,d] : root.at("definitions").items()) {
        string path = "/definitions/" + i;
        auto scope = globals;
        scope.declare(d.at("scope"),path + "/scope");
        validateBindings(d,scope,path);
        const auto ports = validatePorts(scope,d.at("ports"),path + "/ports");
        const auto &impl = d.at("implementation");
        path += "/implementation";
        if (impl.at("kind") != "native") validateExternal(impl,scope,d.at("ports"),ports,path,sim);
        if (impl.at("kind") != "externalSV") {
            const auto &logic = impl.at("logic");
            require(sim || logic.at("headers").empty(),path + "/logic/headers","Unexpected simulation headers");
            validateLogic(scope,logic,ports,path + "/logic");
        }
    }
    if (root.contains("driver")) validatePorts(globals,root.at("driver").at("ports"),"/driver/ports",true);
    for (size_t i = 0; i < types.size(); ++i)
        require(used.contains("T" + std::to_string(i)),"/types/" + std::to_string(i),
                "Unreachable type",ErrorCode::IR_UNREACHABLE);
}
} // namespace vulir::statics
