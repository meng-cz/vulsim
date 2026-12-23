// Exercise scheduler stages without invoking the parser or a code generator.
#include "module/scheduling_stages.hpp"
#include "module/instance.hpp"
#include "elaboration/definition.hpp"
#include "errormsg.hpp"
#include <iostream>
#include <stdexcept>

using namespace vulmodule::scheduling;

namespace {
void check(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}

template<class F>
void expectError(const std::string &message, F run) {
    try {
        run();
    } catch (const VulException &err) {
        if (err.getError().msg.find(message) != std::string::npos) return;
        throw;
    }
    throw std::runtime_error("Missing diagnostic: " + message);
}

Instance instance(VulInstanceID id, const std::string &name, const Instance &parent = {}) {
    auto node = std::make_shared<VulStaticModuleInstance>();
    node->instance_id = id;
    node->module_name = name;
    if (parent) {
        node->instance_path = parent->instance_path;
        node->parent = parent;
        parent->children.push_back(node);
    }
    node->instance_path.push_back(name);
    return node;
}

void testConnections() {
    auto root = instance(10, "root");
    auto driver = instance(5, "driver", root);
    auto main = instance(3, "TestMain", root);
    auto island = instance(1, "island", root);
    island->clock_domain = "root"; // An explicit boundary even at the same frequency.
    driver->requests["send"].array_size = 1;
    driver->tick_blocks.emplace_back().codelines = {"send();"};
    for (const auto &port : {"second", "first"}) {
        main->services[port].array_size = 1;
        main->serv_logic_blocks[port] = {};
        auto &conn = root->concrete_connections.emplace_back();
        conn.req_instance = "driver";
        conn.req_name = "send";
        conn.serv_instance = "TestMain";
        conn.serv_name = port;
    }

    auto domain = indexDomain(root);
    check(domain.members.size() == 3 && domain.boundaries == std::vector{island}, "clock boundary");
    auto calls = buildCallGraph(domain);
    const auto first = domain.serviceIds.at({3, "first", 0, true});
    const auto second = domain.serviceIds.at({3, "second", 0, true});
    check(calls.edges.at(tickId(5)) == std::vector{second, first}, "broadcast order");

    std::vector<ServiceCallback> callbacks{{{"first", 0}}, {{"other", 0}}, {{"second", 0}}};
    auto callers = analyzeCalls(domain, calls, callbacks);
    check(callers.at(first) == 5 && callers.at(second) == 5, "tick caller");
    check(callbacks[0].endpoint.first == "second" && callbacks[0].on_execute &&
          !callbacks[1].on_execute && callbacks[1].endpoint.first == "other" &&
          callbacks[2].endpoint.first == "first" && callbacks[2].on_execute, "callback slots");

    calls.stages = {{first, second}};
    expectError("Repeated call to service on PIPELINE route", [&] { analyzeCalls(domain, calls, callbacks); });
    calls.edges.clear();
    callbacks = {{{"second", 0}}, {{"first", 0}}};
    check(analyzeCalls(domain, calls, callbacks).empty(), "pipeline became a tick caller");
    check(callbacks[0].endpoint.first == "first" && callbacks[1].endpoint.first == "second" &&
          callbacks[0].on_execute && callbacks[1].on_execute, "pipeline callback order");

    root->concrete_connections.front().serv_instance = "island";
    expectError("Transaction crosses a clock boundary", [&] { indexDomain(root); });
}

void testSpecializedCalls() {
    auto root = instance(1, "root");
    auto shared = std::make_shared<vulcomponent::Definition>();
    auto other = std::make_shared<vulcomponent::Definition>();
    for (unsigned id : {2, 3, 4}) {
        auto driver = instance(id, "driver" + std::to_string(id), root);
        driver->definition = id == 4 ? other : shared;
        driver->connection_config["REVERSE"] = id == 4;
        auto &send = driver->requests["send"];
        auto &receive = driver->services["receive"];
        send.array_size = receive.array_size = 2;
        send.port_dims = receive.port_dims = {2};
        driver->serv_logic_blocks["receive"].codelines = {
            "if constexpr (REVERSE) send<1 - IDX_DIM(0)>(); else send<IDX>();"};
        driver->tick_blocks.emplace_back().codelines = {"send<1>();"};
        driver->tick_blocks.emplace_back().codelines = {R"vul(debug("send<1>()");)vul", "local();"};
        driver->child_service_shapes["local"] = {};
        auto sink = instance(id + 10, "sink" + std::to_string(id), root);
        sink->services["in"] = receive;
        sink->serv_logic_blocks["in"] = {};
    }
    auto domain = indexDomain(root);
    for (unsigned id : {2, 3, 4}) {
        for (unsigned slot : {0, 1})
            domain.outgoing[{id, "send", slot, false}] = {{id + 10, "in", slot, true}};
        domain.aliases[{id, "local", 0}] = {id + 10, "in", 0, true};
    }
    auto calls = buildCallGraph(domain);
    for (unsigned id : {2, 3, 4}) {
        const auto first = domain.serviceIds.at({id + 10, "in", 0, true});
        const auto second = domain.serviceIds.at({id + 10, "in", 1, true});
        check(calls.edges.at(tickId(id)) == std::vector{second, first}, "tick order or physical route");
        for (unsigned slot : {0, 1}) {
            const auto service = domain.serviceIds.at({id, "receive", slot, true});
            const auto target = (id == 4 ? 1 - slot : slot) ? second : first;
            check(calls.edges.at(service) == std::vector{target}, "definition or service slot reused");
        }
    }
}

void testUpdateOrder() {
    auto root = instance(10, "root");
    auto high = instance(7, "high", root);
    auto leaf = instance(20, "leaf", high);
    auto low = instance(2, "low", root);
    instance(5, "free", root);
    instance(15, "other_free", root); // Newly ready IDs 10 and 2 must preempt this one.
    instance(1, "other", root)->clock_div = 2;
    auto &before = root->serv_logic_blocks["before"];
    before.with_priority = true;
    before.priority = 10;
    auto &after = root->serv_logic_blocks["after"];
    after.with_priority = true;
    after.priority = -10;

    auto domain = indexDomain(root);
    TickCallers callers{{domain.serviceIds.at({10, "before", 0, true}), leaf->instance_id},
                        {domain.serviceIds.at({10, "after", 0, true}), low->instance_id}};
    const auto edges = priorityEdges(domain, callers);
    check(edges.at(20).contains(10) && edges.at(10).contains(2) && edges.at(20).contains(2),
          "priority relative to local tick");
    auto local = projectEdges(domain, edges);
    check(local.at(10).at(7).contains(10) && local.at(10).at(7).contains(2), "ancestor projection");
    check(sortUpdates(root, local, domain, callers) == std::vector<VulInstanceID>{5, 7, 10, 2, 15},
          "priority, numeric ID tie-break or clock partition");
    check(sortUpdates(high, local, domain, callers) == std::vector<VulInstanceID>{7, 20},
          "unexpected nested update constraint");

    local[10][2].insert(7);
    expectError("Cyclic update constraints found in instance update order graph at root:",
                [&] { sortUpdates(root, local, domain, callers); });
    callers[domain.serviceIds.at({10, "before", 0, true})] = 10;
    expectError("called by its own tick block", [&] { priorityEdges(domain, callers); });
}
} // namespace

int main() try {
    testConnections();
    testSpecializedCalls();
    testUpdateOrder();
    std::cout << "Scheduling stage checks passed\n";
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
