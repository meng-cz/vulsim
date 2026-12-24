#pragma once

#include "schedule.hpp"
#include <compare>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Internal interfaces between the stages of setupUpdateSequence.
namespace vulmodule::scheduling {
using Instance = std::shared_ptr<VulStaticModuleInstance>;
using BlockId = std::uint64_t;

// The low word is zero for a tick and a one-based slot for a service body.
constexpr BlockId tickId(VulInstanceID id) { return BlockId{id} << 32; }
constexpr VulInstanceID ownerId(BlockId id) { return static_cast<VulInstanceID>(id >> 32); }
constexpr bool isTick(BlockId id) { return static_cast<std::uint32_t>(id) == 0; }

struct Endpoint {
    VulInstanceID instance;
    std::string name;
    std::uint32_t index;
    bool service;
    auto operator<=>(const Endpoint &) const = default;
};

struct ServiceNode {
    std::string port;
    std::uint32_t index;
    const VulLogicBlock *logic; // Owned by the instance retained in Domain.
};

struct Domain {
    std::vector<Instance> members;    // Breadth first, in declaration order.
    std::vector<Instance> boundaries; // Independent roots for the next pass.
    std::unordered_map<VulInstanceID, Instance> instances;
    std::map<Endpoint, std::vector<Endpoint>> outgoing;
    std::map<std::tuple<VulInstanceID, std::string, std::uint32_t>, Endpoint> aliases;
    std::map<Endpoint, BlockId> serviceIds;
    std::unordered_map<BlockId, ServiceNode> services;
    std::unordered_map<BlockId, std::string> names;
    std::unordered_map<VulInstanceID, std::vector<BlockId>> priorities;

    void resolve(const Endpoint &start, std::vector<BlockId> &targets) const;
};

struct CallGraph {
    std::unordered_map<BlockId, std::vector<BlockId>> edges;
    // Group roots by pipeline stage. These do not impose tick priorities.
    std::vector<std::vector<BlockId>> stages;
};

// Kept only when the clock domain needs action scheduling. A call site may
// reach several concrete services through a broadcast or a port selection.
struct CallRoute {
    size_t offset;
    std::vector<BlockId> targets;
    bool immediate = false; // A bound TestMain request returning before sim_execute().
    VulDebugLoc location;
    vector<string> ports; // Concrete slots only for requests checked by the stage CFG.
};
using CallRoutes = std::vector<CallRoute>;
struct ActionCalls {
    std::map<std::pair<VulInstanceID, size_t>, CallRoutes> ticks, pipelines;
    std::map<BlockId, CallRoutes> services;
};

// Reuse only the harness slots owned by a group of callbacks. Keep each
// endpoint's original slot across independent requests and execution phases.
class CallbackOrder {
    std::map<ServiceEndpoint, size_t> positions;
    std::vector<size_t> slots;
    std::vector<ServiceEndpoint> ordered;
    std::vector<ServiceCallback> &callbacks;
public:
    explicit CallbackOrder(std::vector<ServiceCallback> &out);
    void collect(const ServiceEndpoint &endpoint);
    void finishGroup(bool on_execute = true);
};

using TickCallers = std::unordered_map<BlockId, VulInstanceID>;
using OrderGraph = std::unordered_map<VulInstanceID, std::unordered_set<VulInstanceID>>;
using LocalOrders = std::unordered_map<VulInstanceID, OrderGraph>;

Domain indexDomain(const Instance &root);
CallGraph buildCallGraph(const Domain &domain, ActionCalls *actions = nullptr);
void scheduleActions(const Domain &domain, std::vector<ServiceCallback> &callbacks,
                     std::ostream *explain, bool hardware_only);
TickCallers analyzeCalls(const Domain &domain, const CallGraph &calls, std::vector<ServiceCallback> &callbacks);
OrderGraph priorityEdges(const Domain &domain, const TickCallers &callers);
LocalOrders projectEdges(const Domain &domain, const OrderGraph &edges);
std::vector<VulInstanceID> sortUpdates(const Instance &instance, const LocalOrders &orders,
                                       const Domain &domain, const TickCallers &callers);
} // namespace vulmodule::scheduling
