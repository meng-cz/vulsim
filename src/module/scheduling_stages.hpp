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

using TickCallers = std::unordered_map<BlockId, VulInstanceID>;
using OrderGraph = std::unordered_map<VulInstanceID, std::unordered_set<VulInstanceID>>;
using LocalOrders = std::unordered_map<VulInstanceID, OrderGraph>;

Domain indexDomain(const Instance &root);
CallGraph buildCallGraph(const Domain &domain);
TickCallers analyzeCalls(const Domain &domain, const CallGraph &calls, std::vector<ServiceCallback> &callbacks);
OrderGraph priorityEdges(const Domain &domain, const TickCallers &callers);
LocalOrders projectEdges(const Domain &domain, const OrderGraph &edges);
std::vector<VulInstanceID> sortUpdates(const Instance &instance, const LocalOrders &orders,
                                       const Domain &domain, const TickCallers &callers);
} // namespace vulmodule::scheduling
