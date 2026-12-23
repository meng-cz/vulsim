#include "session.hpp"
#include "elaboration/definition.hpp"
#include "module/call_analysis.hpp"
#include "instance_graph.h"
#include "port_shape.h"

namespace vulcomponent {

// Follow dependency edges even for release builds without a TestMain. A
// combinational transaction can propagate towards the callee (valid/ARG) or
// back towards the caller (ready/RESP). A registered path cuts the graph.
void checkDependencies(const Instance &root) {
    using namespace vulmodule::detail;
    using Graph = map<string,vector<string>>;
    Graph edges;
    auto endpoint = [](const Instance &m,const string &name,uint32_t slot = 0) {
        auto path = m.concatInstancePath("::",true) + "." + name;
        if (m.queries.contains(name)) return path;
        auto &ports = m.requests.contains(name) ? m.requests : m.services;
        return path + portSubscript(slot,ports.at(name).port_dims);
    };
    auto visit = [&](auto &self, const Instance &m) -> void {
        for (const auto &child : m.children) self(self,*child);
        const ConcreteChildIndex children(m);
        auto transaction = [&](const string &source,const string &dest) {
            edges[source].push_back(dest);
            edges[dest + "/resp"].push_back(source + "/resp");
        };
        for (const auto &conn : m.concrete_connections) {
            const auto &from = conn.req_instance.empty() ? m : *children.at(conn.req_instance);
            const auto &to = conn.serv_instance.empty() ? m : *children.at(conn.serv_instance);
            auto link = [&](uint32_t src,uint32_t dst) {
                transaction(endpoint(from,conn.req_name,src),endpoint(to,conn.serv_name,dst));
            };
            if (conn.req_port_index >= 0) link(conn.req_port_index,conn.serv_port_index);
            else {
                const auto &ports = conn.req_instance.empty() ? from.services : from.requests;
                for (uint32_t i=0; i<ports.at(conn.req_name).array_size; ++i) link(i,i);
            }
        }
        if (m.definition->body != BodyKind::NativeVul) {
            // A port-level summary without slot restrictions covers all slots.
            auto each = [&](const string &name, auto apply) {
                auto &ports = m.requests.contains(name) ? m.requests : m.services;
                auto count = m.queries.contains(name) ? 1u : ports.at(name).array_size;
                for (uint32_t slot=0; slot<count; ++slot) apply(endpoint(m,name,slot));
            };
            for (const auto &[service,requests] : m.definition->calls) {
                if (service == "tick") continue;
                each(service,[&](const string &source) {
                    for (const auto &request : requests)
                        each(request,[&](const string &dest) { transaction(source,dest); });
                });
            }
            for (const auto &[out,inputs] : m.definition->combinational) {
                each(out,[&](const string &dest) {
                    for (const auto &in : inputs)
                        each(in,[&](const string &source) {
                            edges[source + (m.requests.contains(in) ? "/resp" : "")].push_back(
                                dest + (m.services.contains(out) ? "/resp" : ""));
                        });
                });
            }
            return;
        }
        map<std::pair<string,uint32_t>,string> aliases;
        for (const auto &use : m.child_service_uses)
            aliases[{use.alias_name,use.alias_index}] =
                endpoint(*children.at(use.instance_name),use.service_name,use.service_port_index);
        for (const auto &[name,logic] : m.serv_logic_blocks) {
            if (!m.services.contains(name)) continue;
            const auto &p = m.services.at(name);
            auto config = m.connection_config;
            const auto text = joinCode(logic.cond_codelines) + "\n" + joinCode(logic.codelines);
            for (uint32_t idx=0; idx<p.array_size; ++idx) {
                config["IDX"] = idx;
                TransactionText code(activeConstexprCode(lowerPortIndexDims(text,p.port_dims,config),config));
                auto source = endpoint(m,name,idx);
                auto link = [&](const string &port, const vector<ConfigRealValue> &dims, bool alias) {
                    for (const auto &[offset,expr] : code.indices(port))
                        for (auto slot : portCallSlots(dims,expr,config))
                            transaction(source,alias ? aliases.at({port,slot}) : endpoint(m,port,slot));
                };
                for (const auto &[request,r] : m.requests) link(request,r.port_dims,false);
                for (const auto &[alias,dims] : m.child_service_shapes) link(alias,dims,true);
            }
        }
    };
    visit(visit,root);
    std::set<string> done,active;
    vector<string> chain;
    auto check = [&](auto &self,const string &port) -> void {
        if (done.contains(port)) return;
        if (!active.insert(port).second) {
            string message = "E_TIMING: Cyclic call detected: ";
            for (auto &entry : chain) message += entry + " -> ";
            throw VulException(message + port);
        }
        chain.push_back(port);
        if (auto next = edges.find(port); next != edges.end())
            for (auto &to : next->second) self(self,to);
        chain.pop_back();
        active.erase(port);
        done.insert(port);
    };
    for (const auto &[port,_] : edges) check(check,port);
}
} // namespace vulcomponent
