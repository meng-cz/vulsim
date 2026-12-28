#include "tree.hpp"
#include "capture_bridge.hpp"
#include "module/definition.hpp"
#include "instance_graph.h"
#include "port_shape.h"

namespace vulir::statics {
namespace {
using namespace tree;
using Module = VulStaticModuleInstance;
using Dims = vector<ConfigRealValue>;
using InstanceIds = std::unordered_map<VulInstanceID,string>;

Json captureClocks(const VulClockPlan &plan) {
    Json out = Json::array();
    uint32_t bit = 1;
    for (const auto &[name,i] : plan.sources)
        out[i] = {{"kind","source"},{"name",name},{"inputBit",i ? bit++ : 0}};
    for (size_t i = 0; i < plan.clocks.size(); ++i) {
        const auto &c = plan.clocks[i];
        if (c.divisor > 1)
            out[i] = {{"kind","divider"},{"parent",cid(c.parent)},{"divisor",c.divisor},{"phase",c.phase}};
    }
    return out;
}

void captureInstance(Json &row, const Module &m, const InstanceIds &ids) {
    const ConcreteChildIndex children(m);
    auto endpoint = [&](const Module &node, const string &port, const Dims &coord) -> Json {
        return {{"instance",ids.at(node.instance_id)},{"port",port},{"coord",coord}};
    };
    row["clock"] = cid(m.clock_id);
    row["clockDiv"] = m.clock_div;
    row["clockPhase"] = m.clock_phase;
    if (!m.clock_domain.empty()) row["clockDomain"] = m.clock_domain;
    for (auto key : {"clockWires","children","connections","aliases","asyncPorts","asyncRoutes","queueClocks"})
        row[key] = Json::array();
    for (const auto &wire : m.clock_wires)
        row["clockWires"].push_back({{"kind",wire.starts_with("__vul_c") ? "clock" : "enable"},
                                    {"clock","C" + wire.substr(7)}});
    for (const auto &c : m.children)
        row["children"].push_back({{"slot",c->instance_decl_name},{"coord",c->instance_array_indices},
                                   {"instance",ids.at(c->instance_id)}});
    for (const auto &edge : m.concrete_connections) {
        const auto &a = edge.req_instance.empty() ? m : *children.at(edge.req_instance);
        const auto &b = edge.serv_instance.empty() ? m : *children.at(edge.serv_instance);
        const auto &from = (&a == &m ? a.services : a.requests).at(edge.req_name);
        const auto &to = (&b == &m && b.requests.contains(edge.serv_name) ? b.requests : b.services).at(edge.serv_name);
        const bool whole = edge.req_port_index < 0;
        const auto slots = whole ? from.array_size : 1;
        for (uint32_t n = 0; n < slots; ++n)
            row["connections"].push_back({
                {"from",endpoint(a,from.name,portCoordinates(whole ? n : edge.req_port_index,from.port_dims))},
                {"to",endpoint(b,to.name,portCoordinates(whole ? n : edge.serv_port_index,to.port_dims))}});
    }
    auto alias = [&](const string &kind, const string &name, const Dims &dims, size_t slot, Json target) {
        auto &list = row["aliases"];
        if (!slot) list.push_back({{"kind",kind},{"name",name},{"dims",dims},{"targets",Json::array()}});
        list.back()["targets"][slot] = std::move(target);
    };
    for (const auto &u : m.child_service_uses) {
        const auto &c = *children.at(u.instance_name);
        alias("service",u.alias_name,m.child_service_shapes.at(u.alias_name),u.alias_index,
              endpoint(c,u.service_name,portCoordinates(u.service_port_index,c.services.at(u.service_name).port_dims)));
    }
    for (const auto &u : m.child_query_uses)
        alias("query",u.alias_name,u.return_dims,u.alias_index,endpoint(*children.at(u.instance_name),u.query_name,{}));

    for (const auto &[name,p] : m.async_ports)
        row["asyncPorts"].push_back({{"port",name},{"forwarded",p.forwarded},{"callerClock",cid(p.caller_clock)}});
    for (const auto &r : m.async_routes) {
        Json target = r.queue ? Json{{"kind","queue"},{"queue",r.target},{"side",r.enq ? "enq" : "deq"}}
                              : Json{{"kind","port"},{"port",r.target}};
        row["asyncRoutes"].push_back({{"from",endpoint(*children.at(r.child),r.port,{})},{"to",std::move(target)}});
    }
    for (const auto &[name,q] : m.queue_clocks)
        row["queueClocks"].push_back({{"queue",name},{"writer",cid(q.writer)},{"reader",cid(q.reader)},{"cdc",q.cdc}});
}

void capturePlan(Json &doc, const Nodes &nodes, const InstanceIds &ids) {
    auto &plan = doc["execution"] = Json{{"domains",Json::array()},{"logicOrder",Json::array()}};
    for (const auto &node : nodes) {
        if (node->logic_order.empty() || node->definition->external()) continue;
        Json order = Json::array();
        for (const auto &[key,rank] : node->logic_order)
            order[rank] = key.first.empty() ? Json{{"kind","tick"},{"index",key.second}}
                : Json{{"kind","service"},{"port",key.first},{"slot",key.second}};
        plan["logicOrder"].push_back({{"instance",ids.at(node->instance_id)},{"order",std::move(order)}});
    }
    const auto variants = planVariants(doc);
    for (size_t i = 0; i < nodes.size(); ++i)
        doc.at("instances").at(i)["variant"] = variants.at(i);
    for (const auto &domain : domains(doc.at("instances"))) {
        const auto &root = *nodes.at(domain.root);
        Json d{{"root",iid(domain.root)},{"clock",cid(root.clock_id)}};
        if (doc.at("target").at("route") != "sim") d["mode"] = "hardware";
        else if (root.action_order.empty()) {
            d["mode"] = "hierarchical";
            d["updates"] = Json::array();
            for (auto owner : domain.members) {
                Json order = Json::array();
                for (auto old : nodes[owner]->update_seq) order.push_back(ids.at(old));
                d["updates"].push_back({{"owner",iid(owner)},{"order",std::move(order)}});
            }
        } else {
            d["mode"] = "flat";
            d["actions"] = Json::array();
            for (const auto &a : root.action_order)
                d["actions"].push_back({{"instance",ids.at(a.instance)},{"kind",a.fixed_pipeline ? "fixedPipeline" : "tick"},
                                        {"index",a.index}});
        }
        plan["domains"].push_back(std::move(d));
    }
}

void captureDriver(Json &driver, const VulStaticTestHarnessModule &test) {
    driver["globals"] = captureBlock(test.globalCodes);
    driver["simulation"] = captureBlock(test.test_codelines);
    driver["bindings"] = Json::array();
    driver["services"] = Json::array();
    driver["callbacks"] = Json::array();
    for (const auto &port : driver.at("ports")) {
        const auto &name = str(port.at("name"));
        const auto dims = port.value("dims",Dims{});
        uint32_t count = 1;
        for (auto dim : dims) count *= dim;
        for (uint32_t i = 0; i < count; ++i) {
            auto coord = portCoordinates(i,dims);
            driver["bindings"].push_back({{"port",name},{"coord",coord},
                {"dut",{{"instance","I0"},{"port",name},{"coord",coord}}}});
        }
    }
    for (const auto &name : test.service_order) {
        const auto &s = test.services.at(name);
        Json body{{"port",name},{"body",captureBlock(s.codelines)}};
        if (s.has_handshake) body["ready"] = writeCodeJson(s.cond);
        driver["services"].push_back(std::move(body));
    }
    for (const auto &cb : test.callback_order) {
        const auto &[name,n] = cb.endpoint;
        driver["callbacks"].push_back({{"port",name},{"coord",portCoordinates(n,test.services.at(name).port_dims)},
                                       {"phase",cb.on_execute ? "execute" : "immediate"}});
    }
}

} // namespace

Nodes preorder(const VulConcreteProject &project) {
    Nodes result, pending{project.top_module_instance};
    while (!pending.empty()) {
        auto current = pending.back();
        pending.pop_back();
        pending.insert(pending.end(),current->children.rbegin(),current->children.rend());
        result.push_back(std::move(current));
    }
    return result;
}

void captureTree(Json &doc, const VulStaticProject &project, const Nodes &nodes) {
    InstanceIds ids;
    for (size_t i = 0; i < nodes.size(); ++i) ids.emplace(nodes[i]->instance_id,tree::iid(i));
    doc["clocks"] = captureClocks(*nodes.front()->clock_plan);
    for (size_t i = 0; i < nodes.size(); ++i) {
        auto &row = doc.at("instances").at(i);
        captureInstance(row,*nodes[i],ids);
    }
    capturePlan(doc,nodes,ids);
    if (doc.contains("driver")) captureDriver(doc.at("driver"),project.test_harness);
}
} // namespace vulir::statics
