#include "tree.hpp"
#include "bridge.hpp"
namespace vulir::statics {
namespace {
using namespace tree;
using Module = VulStaticModuleInstance;
using Dims = vector<ConfigRealValue>;

std::shared_ptr<VulClockPlan> assembleClocks(const Json &rows) {
    auto plan = std::make_shared<VulClockPlan>();
    plan->sources.clear();
    plan->clocks.clear();
    for (const auto &c : rows) {
        const auto i = uint32_t(plan->clocks.size());
        if (c.at("kind") == "source") {
            plan->sources.emplace(str(c.at("name")),i);
            plan->clocks.push_back({i,i,1});
        } else {
            const auto parent = staticIndex<'C'>(c.at("parent"));
            plan->clocks.push_back({parent,plan->clocks.at(parent).source,c.at("divisor"),c.at("phase")});
        }
    }
    return plan;
}

uint32_t flat(const Json &ref, const VulStaticReqServ &port) {
    uint32_t n = 0;
    for (size_t i = 0; i < port.port_dims.size(); ++i)
        n = n*port.port_dims[i] + ref.at("coord").at(i).get<uint32_t>();
    return n;
}

void assembleConnections(const Json &row, Module &m, const Nodes &nodes) {
    auto owner = [&](const Json &ref) -> const Module & { return *nodes.at(staticIndex<'I'>(ref.at("instance"))); };
    for (const auto &edge : row.at("connections")) {
        const auto &from = edge.at("from"), &to = edge.at("to");
        const auto &a = owner(from), &b = owner(to);
        auto &e = m.concrete_connections.emplace_back();
        e.req_name = str(from.at("port"));
        e.serv_name = str(to.at("port"));
        if (&a != &m) e.req_instance_base = e.req_instance = a.instance_path.back();
        if (&b != &m) e.serv_instance_base = e.serv_instance = b.instance_path.back();
        else m.child_driven_ports.insert(e.serv_name);
        e.req_port_index = flat(from,(&a == &m ? a.services : a.requests).at(e.req_name));
        e.serv_port_index = flat(to,(&b == &m && b.requests.contains(e.serv_name) ? b.requests : b.services).at(e.serv_name));
    }
    for (const auto &alias : row.at("aliases")) {
        const auto &name = str(alias.at("name"));
        const auto dims = alias.at("dims").get<Dims>();
        ConfigRealValue slot = 0;
        for (const auto &target : alias.at("targets")) {
            const auto &child = owner(target);
            const auto &port = str(target.at("port"));
            const auto &instance = child.instance_path.back();
            if (alias.at("kind") == "service") {
                const auto &sig = child.services.at(port);
                if (!slot) {
                    m.child_service_shapes.emplace(name,dims);
                    m.child_service_signatures.emplace(name,sig);
                }
                m.child_service_uses.push_back({name,instance,port,!dims.empty(),slot,flat(target,sig)});
            } else {
                m.child_query_uses.push_back({name,instance,port,child.queries.at(port).ret_type,dims,slot});
            }
            ++slot;
        }
    }
    m.child_service_ports_materialized = true;
    for (const auto &p : row.at("asyncPorts")) {
        auto &port = m.async_ports.at(str(p.at("port")));
        port.forwarded = p.at("forwarded");
        port.caller_clock = staticIndex<'C'>(p.at("callerClock"));
    }
    for (const auto &r : row.at("asyncRoutes")) {
        const auto &from = r.at("from"), &to = r.at("to");
        const auto &child = owner(from);
        const auto &port = str(from.at("port"));
        const bool queue = to.at("kind") == "queue";
        m.async_routes.push_back({child.instance_path.back(),port,str(to.at(queue ? "queue" : "port")),queue,
                                  child.async_ports.at(port).enq});
    }
    for (const auto &q : row.at("queueClocks"))
        m.queue_clocks[str(q.at("queue"))] = {staticIndex<'C'>(q.at("writer")),staticIndex<'C'>(q.at("reader")),q.at("cdc")};
}

void assemblePlan(const Json &execution, const Nodes &nodes) {
    auto node = [&](const Json &ref) -> Module & { return *nodes.at(staticIndex<'I'>(ref)); };
    for (const auto &d : execution.at("domains")) {
        if (d.contains("updates"))
            for (const auto &u : d.at("updates")) {
                auto &seq = node(u.at("owner")).update_seq;
                for (const auto &item : u.at("order")) seq.push_back(node(item).instance_id);
            }
        if (d.contains("actions"))
            for (const auto &a : d.at("actions"))
                node(d.at("root")).action_order.push_back({node(a.at("instance")).instance_id,
                    a.at("index"),a.at("kind") == "fixedPipeline"});
    }
    for (const auto &r : execution.at("logicOrder")) {
        auto &ranks = node(r.at("instance")).logic_order;
        for (const auto &item : r.at("order")) {
            ServiceEndpoint key = item.at("kind") == "tick" ? ServiceEndpoint{"",item.at("index")}
                : ServiceEndpoint{str(item.at("port")),item.at("slot")};
            ranks.emplace(key,ranks.size());
        }
    }
}

void assembleHarness(const Json &doc, VulEmissionProject &project, size_t count) {
    auto &top = project.top_module_instance;
    if (doc.at("target").at("rootPath") == "top") {
        top->instance_path = {"top"};
        return;
    }
    // A release build can retain the harness naming context without a driver.
    top->instance_path = {"sim","top"};
    auto &sim = project.sim_top;
    sim = std::make_shared<Module>();
    sim->instance_id = count+1;
    sim->module_name = "SimTop";
    sim->instance_path = {"sim"};
    top->parent = sim;
    auto add = [&](const auto &child) {
        sim->children.push_back(child);
        auto &slot = sim->instances[child->instance_path.back()];
        slot.name = child->instance_path.back();
        slot.module_name = child->module_name;
    };
    if (doc.contains("driver")) {
        const auto &driver = doc.at("driver");
        auto &test = project.test_harness;
        test.globalCodes = assembleBlock(driver.at("globals"));
        test.test_codelines = assembleBlock(driver.at("simulation"));
        for (const auto &body : driver.at("services")) {
            const auto &name = str(body.at("port"));
            test.service_order.push_back(name);
            auto &service = test.services.at(name);
            service.codelines = assembleBlock(body.at("body"));
            if (body.contains("ready")) service.cond = str(body.at("ready").at("text"));
        }
        for (const auto &cb : driver.at("callbacks")) {
            const auto &name = str(cb.at("port"));
            test.callback_order.push_back({{name,flat(cb,test.services.at(name))},cb.at("phase") == "execute"});
        }
        auto main = std::make_shared<Module>();
        main->module_name = "TestMain";
        main->instance_path = {"sim","main"};
        main->instance_id = count;
        main->parent = sim;
        main->requests = test.requests;
        main->queries = test.queries;
        for (const auto &[name,s] : test.services) main->services.emplace(name,s);
        add(main);
        for (const auto &binding : driver.at("bindings")) {
            const auto &name = str(binding.at("port"));
            if (test.queries.contains(name)) continue;
            const bool input = test.requests.contains(name);
            auto &e = sim->concrete_connections.emplace_back();
            e.req_instance = e.req_instance_base = input ? "main" : "top";
            e.serv_instance = e.serv_instance_base = input ? "top" : "main";
            e.req_name = e.serv_name = name;
            e.req_port_index = e.serv_port_index = flat(binding,input ? test.requests.at(name) : main->services.at(name));
        }
    }
    add(top);
}
} // namespace

void assembleTree(const StaticProject &model, VulEmissionProject &project, const Nodes &nodes) {
    project.top_module_instance = nodes.front();
    assembleHarness(model.records(),project,nodes.size());
    auto plan = assembleClocks(model.records().at("clocks"));
    for (size_t i = 0; i < nodes.size(); ++i) {
        auto &m = *nodes[i];
        const auto instance = model.instances().row({uint32_t(i)});
        const auto &row = instance.record;
        m.preorder_index = i;
        m.definition_variant = instance.variant();
        m.clock_plan = plan;
        m.clock_id = instance.clock().index;
        m.clock_domain = row.value("clockDomain",string{});
        m.clock_div = row.at("clockDiv");
        m.clock_phase = row.at("clockPhase");
        for (const auto &w : row.at("clockWires"))
            m.clock_wires.insert(string(w.at("kind") == "clock" ? "__vul_c" : "__vul_e") +
                                 std::to_string(staticIndex<'C'>(w.at("clock"))));
        for (const auto &c : row.at("children")) {
            auto child = nodes.at(staticIndex<'I'>(c.at("instance")));
            child->parent = nodes[i];
            child->instance_decl_name = tree::str(c.at("slot"));
            child->instance_array_indices = c.at("coord").get<Dims>();
            child->instance_path = m.instance_path;
            child->instance_path.push_back(concreteInstanceName(child->instance_decl_name,child->instance_array_indices));
            m.children.push_back(std::move(child));
        }
        if (i) {
            auto &slot = m.requireParent()->instances.at(m.instance_decl_name);
            slot.clock_div = m.clock_div;
            slot.clock_phase = m.clock_phase;
            slot.clock_domain = m.clock_domain;
        }
        assembleConnections(row,m,nodes);
    }
    assemblePlan(model.execution(),nodes);
}
} // namespace vulir::statics
