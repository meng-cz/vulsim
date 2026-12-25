#include "vulir/location_error.hpp"
#include "detail.hpp"
#include "configexpr.hpp"
#include "types/layout.hpp"
#include "instance_graph.h"
#include "apiinline/utils.hpp"
#include "stringop.hpp"
#include <set>

namespace vulmodule::detail {
namespace {
void checkCalls(const VulStaticModuleInstance &mod, const vector<string> &lines, bool read_only) {
    if (lines.empty() || (mod.async_ports.empty() && mod.async_queues.empty())) return;
    auto tokens = apiinline::tokenizeWithLibclang(apiinline::joinLines(lines));
    for (size_t i = 0; i + 2 < tokens.size(); ++i) {
        if (tokens[i + 1].spelling != ".") continue;
        if (i && (tokens[i-1].spelling == "." || tokens[i-1].spelling == "->")) continue;
        const auto &name = tokens[i].spelling;
        if (mod.async_queues.contains(name))
            throw VulException("ASYNCQUEUE " + name + " is connection-only; call a declared alias");
        auto it = mod.async_ports.find(name);
        if (it == mod.async_ports.end()) continue;
        const auto &port = it->second;
        const auto &method = tokens[i + 2].spelling;
        if (port.forwarded) throw VulException("Forwarded ASYNC port cannot also be called: " + name);
        const bool read = method == (port.enq ? "ready" : "valid");
        if (!read && method != (port.enq ? "enq" : "deq"))
            throw VulException("Invalid ASYNC method " + name + "." + method);
        if (!read && read_only) throw VulException("ASYNC side effect in read-only context: " + name + "." + method);
    }
}
} // namespace

void staticalizeAsync(InstantiationContext &ctx) {
    auto &m = ctx.instance;
    const auto &temp = ctx.temp;
    if (m.clockBoundary() && (!m.services.empty() || !m.requests.empty()))
        throw VulException("A clock boundary permits only QUERY, ASYNCENQ and ASYNCDEQ ports");
    if (temp.async_ports.empty() && temp.async_queues.empty() && temp.async_connections.empty()) return;
    auto number = [&](const string &expr, uint32_t max) -> uint32_t {
        auto n = calculateConstexprValue(expr, ctx.local_config_lib);
        if (n < 1 || n > max) throw VulException("ASYNCQUEUE value out of range [1," +
                                                std::to_string(max) + "]: " + expr);
        return static_cast<uint32_t>(n);
    };
    vulgeneric::PackedLayout layout(ctx.bundle_scope);
    auto typeOf = [&](const string &type) {
        auto t = parseTypeSignature(type, ctx.local_config_lib);
        layout.type(t);
        return t;
    };
    for (const auto &p : temp.async_ports) {
        auto &port = m.async_ports[p.name];
        port.enq = p.enq;
        if (!p.type.empty()) port.type = typeOf(p.type);
        if (!p.width.empty()) port.width = number(p.width, 255);
    }
    std::set<pair<string,bool>> claimed;
    for (const auto &q : temp.async_queues) {
        auto &queue = m.async_queues[q.name];
        queue.name = q.name;
        queue.type = typeOf(q.type);
        queue.depth = number(q.depth, INT32_MAX);
        queue.enq_width = number(q.enq_width, 255);
        queue.deq_width = number(q.deq_width, 255);
        for (bool enq : {true, false}) {
            const auto &alias = enq ? q.enq_alias : q.deq_alias;
            if (alias.empty()) continue;
            auto width = static_cast<uint32_t>(enq ? queue.enq_width : queue.deq_width);
            m.async_ports[alias] = {enq, queue.type, width, q.name};
            claimed.emplace(q.name, enq);
        }
    }

    for (const auto &[a, b, declaration] : temp.async_connections) {
        vulir::withEndpoints(declaration,[&] {
            if (a.child.has_value() == b.child.has_value())
                throw VulException("CONNECT_ASYNCQUEUE requires one child ASYNC port");
        },true);
        const auto &source = a.child ? a : b;
        const auto &target = a.child ? b : a;
        const auto &child = *source.child;
        const string path = a.child ? "/left/child" : "/right/child";
        const auto &dims = vulir::withSource(declaration,path+"/name",[&]() -> const auto & {
            auto it = m.instances.find(child.name);
            if (it == m.instances.end())
                throw VulException("Unknown child instance in CONNECT_ASYNCQUEUE: " + child.name);
            return it->second.array_dims;
        });
        vulir::withSource(declaration,path+"/indices",[&] {
            if (child.indices.size() != dims.size())
                throw VulException("Dimension mismatch for array instance '" + child.name + "'");
        });
        vector<ConfigRealValue> indices;
        for (size_t axis = 0; axis < dims.size(); ++axis) {
            indices.push_back(vulir::withSource(declaration,path+"/indices/"+std::to_string(axis),[&] {
                auto value = calculateConstexprValue(child.indices[axis],ctx.local_config_lib);
                if (value < 0 || value >= dims[axis])
                    throw VulException("CONNECT_ASYNCQUEUE index out of range for '" + child.name +
                                       "': " + std::to_string(value));
                return value;
            }));
        }
        vulir::withSource(declaration,a.child ? "/right" : "/left",[&] {
            VulAsyncRoute route{concreteInstanceName(child.name,indices), source.port,
                                target.queue.empty() ? target.port : target.queue, !target.queue.empty()};
            bool enq;
            if (route.queue) {
                if (!m.async_queues.contains(route.target) || (target.side != "enq" && target.side != "deq"))
                    throw VulException("CONNECT_ASYNCQUEUE expected a local queue.enq or queue.deq");
                enq = target.side == "enq";
            } else {
                auto port = m.async_ports.find(route.target);
                if (port == m.async_ports.end() || !port->second.queue.empty())
                    throw VulException("CONNECT_ASYNCQUEUE expected a local ASYNC port: " + route.target);
                port->second.forwarded = true;
                enq = port->second.enq;
            }
            if (!claimed.emplace(route.target, enq).second)
                throw VulException("ASYNC endpoint already connected or aliased: " + route.target);
            route.source = declaration;
            route.childOnLeft = a.child.has_value();
            route.enq = enq;
            m.async_routes.push_back(route);
        });
    }
    for (const auto &[name, q] : m.async_queues)
        for (bool enq : {true, false})
            if (!claimed.contains({name, enq}))
                throw VulException("Unconnected ASYNCQUEUE endpoint " + name + (enq ? ".enq" : ".deq"));

    for (const auto &tick : temp.tick_blocks) checkCalls(m, tick.codelines, false);
    for (const auto &service : temp.services) {
        checkCalls(m, service.codelines, false);
        if (!service.cond.empty()) checkCalls(m, {service.cond}, true);
    }
    for (const auto &query : temp.queries) checkCalls(m, query.codelines, true);
    for (const auto &reg : temp.registers) checkCalls(m, reg.reset_codelines, true);
    for (const auto &wire : temp.wires) checkCalls(m, wire.reset_codelines, true);
}
} // namespace vulmodule::detail

// During elaboration a parent has already frozen its own ports and parsed
// local queues. Fill only missing facts. Final graph validation below still
// checks direction, duplicate routes, and conflicts with explicit declarations.
void bindChildAsyncFacts(VulStaticModuleInstance &child) {
    auto parent = child.parent.lock();
    if (!parent || child.instance_path.empty()) return;
    for (const auto &route : parent->async_routes) {
        if (route.child != child.instance_path.back()) continue;
        auto found = child.async_ports.find(route.port);
        if (found == child.async_ports.end() || !found->second.queue.empty())
            vulir::withSource(route.source,route.childOnLeft ? "/left/port" : "/right/port",[&] {
                throw VulException("E_BIND: Unknown child ASYNC port: " + route.child + "." + route.port);
            });
        auto &port = found->second;
        if (route.queue) {
            const auto &queue = parent->async_queues.at(route.target);
            if (port.type.type.empty()) port.type = queue.type;
            if (!port.width) port.width = route.enq ? queue.enq_width : queue.deq_width;
        } else {
            const auto &source = parent->async_ports.at(route.target);
            if (port.type.type.empty()) port.type = source.type;
            if (!port.width) port.width = source.width;
        }
    }
}

// Queue types and bus widths flow down the hierarchy, including through
// forwarding modules with no local caller. No transaction scheduler edge.
void bindAsyncQueues(VulStaticModuleInstance &m, bool standalone) {
    VulErrorContextGuard guard("binding ASYNCQUEUE in " + m.concatInstancePath("::", true));
    for (const auto &[name, port] : m.async_ports)
        if (!port.width || port.type.type.empty() || (!standalone && m.parent.expired() && port.queue.empty()))
            throw VulException("E_BIND: Unbound ASYNC port: " + name);
    if (m.async_routes.empty() && std::none_of(m.children.begin(), m.children.end(),
            [](const auto &child) { return !child->async_ports.empty(); })) {
        for (auto &child : m.children) bindAsyncQueues(*child);
        return;
    }
    const ConcreteChildIndex children(m);
    std::set<pair<string,string>> connected;
    for (const auto &r : m.async_routes) {
        vulir::withSource(r.source,r.childOnLeft ? "/left/port" : "/right/port",[&] {
            const auto &child = vulir::withSource(r.source,r.childOnLeft ? "/left/child/name" : "/right/child/name",
                [&]() -> decltype(auto) { return children.at(r.child); });
            auto it = child->async_ports.find(r.port);
            const auto label = r.child + "." + r.port;
            if (it == child->async_ports.end() || !it->second.queue.empty())
                throw VulException("Unknown child ASYNC port: " + label);
            auto &port = it->second;
            if (!connected.emplace(r.child, r.port).second)
                throw VulException("Duplicate ASYNC port connection: " + label);
            vulir::withEndpoints(r.source,[&] {
                if (port.enq != r.enq) throw VulException("ASYNC direction mismatch: " + label);
                const auto &type = r.queue ? m.async_queues.at(r.target).type : m.async_ports.at(r.target).type;
                // Local structs belong to the declaring class. A same-named type in
                // the child is distinct and may even have a different packed layout.
                if (r.queue && std::any_of(m.local_bundles.begin(), m.local_bundles.end(),
                        [&](const auto &bundle) { return bundle.name == type.type; }))
                    throw VulException("ASYNC type crossing a module boundary must be shared: " + type.type);
                const auto width = r.queue ? (r.enq ? m.async_queues.at(r.target).enq_width :
                                                      m.async_queues.at(r.target).deq_width) :
                                             m.async_ports.at(r.target).width;
                if (!port.type.type.empty() && port.type != type) throw VulException("E_BIND: ASYNC type mismatch: " + label);
                if (port.width && port.width != width) throw VulException("E_BIND: ASYNC width mismatch: " + label);
                port.width = width;
                port.type = type;
            },true);
        });
    }
    for (auto &child : m.children) {
        for (const auto &[name, p] : child->async_ports)
            if (p.queue.empty() && !connected.contains({child->instance_path.back(), name}))
                throw VulException("E_BIND: Unconnected child ASYNC port: " + child->instance_path.back() + "." + name);
        bindAsyncQueues(*child);
    }
}

vector<string> VulClockPlan::testConstants() const {
    if (sources.size() > 64)
        throw VulException("At most 64 independent clock sources (including root) fit the test clock mask");
    vector<string> code;
    unsigned bit = 1;
    for (const auto &[name,id] : sources)
        code.push_back("static constexpr uint64_t CLK_" + name + " = 1ULL << " +
                       std::to_string(id ? bit++ : 0) + ";\n");
    return code;
}

// Resolve the actual caller through any number of forwarding ports. A
// clock_domain declaration restarts the chain even inside a stopped parent.
void planClocks(VulStaticModuleInstance &root) {
    auto plan = std::make_shared<VulClockPlan>();
    map<std::tuple<uint32_t,uint32_t,uint32_t>, uint32_t> dividers;
    auto visit = [&](auto &self, VulStaticModuleInstance &m, uint32_t clock) -> void {
        if (!m.clock_domain.empty()) {
            auto [it, fresh] = plan->sources.emplace(m.clock_domain, plan->clocks.size());
            clock = it->second;
            if (fresh) plan->clocks.push_back({clock,clock,1});
        }
        if (m.clock_div > 1) {
            auto [it, fresh] = dividers.emplace(std::make_tuple(clock,m.clock_div,m.clock_phase), plan->clocks.size());
            if (fresh) plan->clocks.push_back({clock, plan->clocks[clock].source, m.clock_div, m.clock_phase});
            clock = it->second;
        }
        m.clock_id = clock;
        m.clock_plan = plan;
        auto need = [&](uint32_t id) {
            if (id != clock) m.clock_wires.insert("__vul_c" + std::to_string(id));
        };
        for (auto &child : m.children) {
            self(self, *child, clock);
            need(child->clock_id);
            for (const auto &wire : child->clock_wires)
                if (wire != "__vul_c" + std::to_string(clock)) m.clock_wires.insert(wire);
        }
        if (m.async_ports.empty() && m.async_queues.empty()) return;
        for (auto &[name, p] : m.async_ports) p.caller_clock = clock;
        for (const auto &[name, q] : m.async_queues) m.queue_clocks[name] = {clock,clock,false};
        const ConcreteChildIndex children(m);
        for (const auto &r : m.async_routes) {
            const auto id = children.at(r.child)->async_ports.at(r.port).caller_clock;
            if (r.queue) {
                auto &q = m.queue_clocks.at(r.target);
                (r.enq ? q.writer : q.reader) = id;
            } else m.async_ports.at(r.target).caller_clock = id;
        }
        for (auto &[name,q] : m.queue_clocks) {
            const auto source = plan->clocks[q.writer].source;
            q.cdc = source != plan->clocks[q.reader].source;
            if (q.cdc) {
                need(q.writer);
                need(q.reader);
            } else {
                need(source);
                for (auto id : {q.writer,q.reader})
                    if (id != source) m.clock_wires.insert("__vul_e" + std::to_string(id));
            }
        }
    };
    visit(visit, root, 0);
}
