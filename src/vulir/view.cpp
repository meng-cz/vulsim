#include "project.hpp"
#include "elaboration/session.hpp"
#include "document_json.hpp"

namespace vulir {
DesignView::DesignView(string json) {
    auto view = parseStrictJson(json);
    auto require = [](bool valid, const string &path, const string &reason) {
        if (!valid) raiseDiagnostic(failure(ErrorCode::IR_JSON,reason,path));
    };
    require(view.is_object(), {}, "Expected view object");
    require(view.contains("instances") && view.at("instances").is_array(), "/instances", "Expected array");
    for (auto &[index,row] : view.at("instances").items()) {
        const auto path = "/instances/" + index;
        require(row.is_object(), path, "Expected instance object");
        if (!row.contains("ready")) continue;
        const auto ready = nlohmann::json::json_pointer(path + "/ready");
        require(row.at("ready").is_object(), ready.to_string(), "Expected service map");
        for (auto &[name,lines] : row.at("ready").items()) {
            const auto service = ready / name;
            require(lines.is_array(), service.to_string(), "Expected array");
            for (size_t i=0; i<lines.size(); ++i) {
                const auto where = (service / i).to_string();
                lines[i] = writeCodeJson(readCodeJson(lines[i],where,true).text, CodePolicy::Auto, where);
            }
        }
    }
    json_ = std::make_shared<const string>(view.dump());
}

DesignView Analysis::view() const {
    using vulcomponent::Json;
    if (!ok()) raiseDiagnostic(status);
    Json result{{"top",entry->top},{"harness",entry->harness},{"backend",target->backend},
                {"route",target->route},{"release",target->release},{"components",project.component_lock}};
    for (const auto &[name, actual] : actuals)
        result["actuals"][name] = {{"form",actual.form},{"value",actual.value},
                                   {"request",actual.request},{"harness",actual.harness}};
    auto &instances = result["instances"] = Json::array();
    auto visit = [&](auto &&self, const VulStaticModuleInstance &m) -> void {
        const auto component = project.selection(m);
        auto row = vulcomponent::describeInterface(m, project.global_bundlelib,
                                                  component ? component->package.get() : nullptr);
        row["path"] = m.instance_path;
        row["module"] = m.module_name;
        row["indices"] = m.instance_array_indices;
        row["clock"] = {m.clock_id, m.clock_domain, m.clock_div, m.clock_phase};
        row["provider"] = m.definition->provider;
        row["update_seq"] = m.update_seq;
        if (component) row["implementation"] = component->implementation.source;
        for (const auto &c : m.concrete_connections)
            row["connections"].push_back({c.req_instance,c.req_name,c.req_port_index,
                                          c.serv_instance,c.serv_name,c.serv_port_index});
        for (const auto &r : m.async_routes)
            row["async"].push_back({r.child,r.port,r.target,r.queue,r.enq});
        for (const auto &[name, logic] : m.serv_logic_blocks) {
            auto &ready = row["ready"][name] = Json::array();
            const auto service = Json::json_pointer("/instances") / instances.size() / "ready" / name;
            for (const auto &line : logic.cond_codelines)
                ready.push_back(writeCodeJson(line, CodePolicy::Auto, (service / ready.size()).to_string()));
        }
        for (const auto &a : m.action_order) row["actions"].push_back({a.instance,a.index,a.fixed_pipeline});
        for (const auto &r : m.roms) row["resources"][r.resource->output] = r.resource->digest;
        instances.push_back(std::move(row));
        for (const auto &child : m.children) self(self,*child);
    };
    visit(visit, *project.top_module_instance);
    return DesignView(std::make_shared<const string>(result.dump()));
}
}

namespace vulir {
vector<size_t> Navigation::find(const SourceRef &source) const {
    vector<size_t> result;
    if (source.unitId.empty()) return result;
    for (size_t i=0;i<records.size();++i) {
        const auto &item = records[i];
        if (item.declaration==source || item.definition==source) result.push_back(i);
    }
    return result;
}

Navigation Analysis::navigation() const {
    if (!ok()) raiseDiagnostic(status);
    Navigation nav{revision,requestId};
    vector<vector<int64_t>> coordinates;
    auto endpoint = [](const string &instance,const string &port) {
        return instance.empty() ? port : instance+"."+port;
    };
    auto visit = [&](auto &&self,const VulStaticModuleInstance &m) -> void {
        const bool top = &m==project.top_module_instance.get();
        const bool synthetic = m.definitionSource.unitId.empty();
        coordinates.emplace_back(m.instance_array_indices.begin(),m.instance_array_indices.end());
        nav.records.push_back({NavigationKind::Instance,m.instance_path,coordinates,m.module_name,
                               m.declarationSource,m.definitionSource,top,synthetic});
        auto ports = [&](const auto &items) {
            for (const auto &[name,_] : items) {
                auto it = m.portSources.find(name);
                nav.records.push_back({NavigationKind::Port,m.instance_path,coordinates,name,
                    it==m.portSources.end() ? SourceRef{} : it->second,{},false,it==m.portSources.end()});
            }
        };
        ports(m.services);
        ports(m.requests);
        ports(m.queries);
        ports(m.async_ports);
        for (const auto &c : m.concrete_connections)
            nav.records.push_back({NavigationKind::Connection,m.instance_path,coordinates,c.toString(),
                c.source,{},false,c.source.nodeId.empty(),endpoint(c.req_instance,c.req_name),
                endpoint(c.serv_instance,c.serv_name),c.req_port_index,c.serv_port_index});
        for (const auto &r : m.async_routes) {
            auto from = endpoint(r.child,r.port);
            auto to = r.target+(r.queue ? (r.enq ? ".enq" : ".deq") : "");
            if (!r.childOnLeft) std::swap(from,to);
            nav.records.push_back({NavigationKind::AsyncConnection,m.instance_path,coordinates,from+" -> "+to,
                                   r.source,{},false,r.source.nodeId.empty(),from,to});
        }
        for (const auto &child : m.children) self(self,*child);
        coordinates.pop_back();
    };
    visit(visit,project.sim_top ? *project.sim_top : *project.top_module_instance);
    return nav;
}
} // namespace vulir
