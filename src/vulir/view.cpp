#include "project.hpp"
#include "elaboration/session.hpp"

namespace vulir {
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
        auto row = vulcomponent::describeInterface(m, project.global_bundlelib,
                                                  m.component ? m.component->package.get() : nullptr);
        row["path"] = m.instance_path;
        row["module"] = m.module_name;
        row["indices"] = m.instance_array_indices;
        row["clock"] = {m.clock_id, m.clock_domain, m.clock_div, m.clock_phase};
        row["provider"] = m.definition->provider;
        row["update_seq"] = m.update_seq;
        if (m.component) row["implementation"] = m.component->implementation.source;
        for (const auto &c : m.concrete_connections)
            row["connections"].push_back({c.req_instance,c.req_name,c.req_port_index,
                                          c.serv_instance,c.serv_name,c.serv_port_index});
        for (const auto &r : m.async_routes)
            row["async"].push_back({r.child,r.port,r.target,r.queue,r.enq});
        for (const auto &[name, logic] : m.serv_logic_blocks) row["ready"][name] = logic.cond_codelines;
        for (const auto &a : m.action_order) row["actions"].push_back({a.instance,a.index,a.fixed_pipeline});
        for (const auto &r : m.roms) row["resources"][r.resource->output] = r.resource->digest;
        instances.push_back(std::move(row));
        for (const auto &child : m.children) self(self,*child);
    };
    visit(visit, *project.top_module_instance);
    return DesignView(result.dump());
}
}
