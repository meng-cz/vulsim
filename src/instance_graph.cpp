#include "vulir/location_error.hpp"
#include "instance_graph.h"
#include "elaboration/definition.hpp"
#include "configexpr.hpp"
#include "module/instance.hpp"
#include <array>

ConcreteChildIndex::ConcreteChildIndex(const VulStaticModuleInstance &parent) {
    nodes.reserve(parent.children.size());
    for (const auto &child : parent.children) {
        const auto &name = child->instance_path.back();
        if (!nodes.emplace(name, child).second)
            throw VulException("Duplicate concrete child instance: " + name);
    }
}

const shared_ptr<VulStaticModuleInstance> &ConcreteChildIndex::at(const string &name) const {
    auto found = nodes.find(name);
    if (found == nodes.end()) throw VulException("Concrete child instance not found: " + name);
    return found->second;
}

namespace {
using Coordinates = std::array<ConfigRealValue, 2>;
struct Match {
    const VulStaticModuleInstance *node = nullptr;
    Coordinates loops{};
    vector<ConfigRealValue> wildcard_dims;
    uint32_t wildcard = 0;
};

ConfigRealValue evaluateIndex(const VulConnIndexExpr &index, const Coordinates &loops,
                              const VulStaticConfigLib &config) {
    if (index.kind == VulConnIndexKind::LoopVar) return loops.at(index.loop_dim);
    if (index.kind == VulConnIndexKind::ConstantExpr) return calculateConstexprValue(index.expr, config);
    string expr;
    for (char c : index.expr) {
        if (c == '$') expr += std::to_string(loops[0]);
        else if (c == '?') expr += std::to_string(loops[1]);
        else expr += c;
    }
    return calculateConstexprValue(expr, config);
}

// Enumerate only dimensions bound by the source or selected by a wildcard.
// A destination expression resolves to a single coordinate per source.
vector<Match> matchChildren(const VulStaticModuleInstance &parent, const ConcreteChildIndex &children,
                            const string &base, const vector<VulConnIndexExpr> &indices,
                            const Coordinates &initial, bool source) {
    if (base.empty()) return {Match{}};
    const auto &dims = parent.instances.at(base).array_dims;
    vector<Match> matches;
    vector<ConfigRealValue> coords(dims.size());
    auto expand = [&](auto &self, size_t d, Match match) -> void {
        if (d == dims.size()) {
            match.node = children.at(concreteInstanceName(base, coords)).get();
            matches.push_back(std::move(match));
            return;
        }
        const auto &idx = indices.at(d);
        const bool wildcard = idx.kind == VulConnIndexKind::Wildcard;
        if (wildcard || (source && idx.kind == VulConnIndexKind::LoopVar)) {
            if (wildcard) match.wildcard_dims.push_back(dims[d]);
            const auto prefix = match.wildcard;
            for (ConfigRealValue i = 0; i < dims[d]; ++i) {
                coords[d] = i;
                if (wildcard) match.wildcard = prefix * dims[d] + i;
                else match.loops.at(idx.loop_dim) = i;
                self(self, d + 1, match);
            }
        } else {
            const auto value = evaluateIndex(idx, match.loops, parent.connection_config);
            if (value < 0 || value >= dims[d]) return;
            coords[d] = value;
            self(self, d + 1, std::move(match));
        }
    };
    expand(expand, 0, Match{nullptr, initial, {}, 0});
    return matches;
}
} // namespace

void materializeConcreteConnections(const shared_ptr<VulStaticModuleInstance> &root) {
    for (const auto &child : root->children) materializeConcreteConnections(child);
    materializeLocalConnections(*root);
}

void materializeLocalConnections(VulStaticModuleInstance &module) {
    const ConcreteChildIndex children(module);
    if (!module.child_service_ports_materialized) {
        vector<VulStaticChildServiceUse> expanded;
        std::map<string, vector<ConfigRealValue>> target_shapes;
        for (const auto &use : module.child_service_uses) {
            const auto &child = children.at(use.instance_name);
            if (!child->services.contains(use.service_name)) throw VulException("Child SERVICE not found for alias " + use.alias_name);
            const auto &service = child->services.at(use.service_name);
            uint64_t count = service.array_size;
            for (auto dim : module.child_service_shapes.at(use.alias_name)) {
                if (count > UINT32_MAX / uint64_t(dim))
                    throw VulException("USE_CHILD_SERVICE dimension product must fit uint32_t for alias " + use.alias_name);
                count *= dim;
            }
            auto [prior, inserted] = target_shapes.emplace(use.alias_name, service.port_dims);
            if (!inserted && prior->second != service.port_dims) throw VulException("USE_CHILD_SERVICE signature mismatch for alias " + use.alias_name + " at " + child->concatInstancePath("::", true));
            for (uint32_t p = 0; p < service.array_size; ++p) {
                auto slot = use;
                slot.alias_index = use.alias_index * service.array_size + p;
                slot.alias_indexed = use.alias_indexed || service.is_arrayed;
                slot.service_port_index = p;
                expanded.push_back(std::move(slot));
            }
        }
        for (auto &[name, shape] : target_shapes)
            module.child_service_shapes[name].insert(module.child_service_shapes[name].end(), shape.begin(), shape.end());
        module.child_service_uses = std::move(expanded);
        module.child_service_ports_materialized = true;
    }
    module.concrete_connections.clear();
    module.child_driven_ports.clear();
    for (const auto &rule : module.req_connections) {
        const auto &req_base = rule.req_instance_base.empty() ? rule.req_instance : rule.req_instance_base;
        const auto &serv_base = rule.serv_instance_base.empty() ? rule.serv_instance : rule.serv_instance_base;
        const auto sources = vulir::withSource(rule.source,"/from/child/indices",[&] { return matchChildren(module, children, req_base, rule.req_indices, {}, true); });
        for (const auto &source : sources) {
            const auto destinations = vulir::withSource(rule.source,"/to/child/indices",[&] { return matchChildren(module, children, serv_base, rule.serv_indices, source.loops, false); });
            for (const auto &destination : destinations) {
                auto conn = rule;
                conn.req_instance = source.node ? source.node->instance_path.back() : "";
                conn.serv_instance = destination.node ? destination.node->instance_path.back() : "";
                conn.req_instance_base = conn.req_instance;
                conn.serv_instance_base = conn.serv_instance;
                conn.req_indices.clear(); conn.serv_indices.clear();
                if (source.node && !destination.node) module.child_driven_ports.insert(rule.serv_name);
                const bool inward = !source.node && !destination.wildcard_dims.empty();
                const bool outward = !destination.node && !source.wildcard_dims.empty();
                if (inward || outward) {
                    const auto &child_port = vulir::withSource(rule.source,inward ? "/to/port" : "/from/port",
                        [&]() -> const auto & {
                            return inward ? destination.node->services.at(rule.serv_name) : source.node->requests.at(rule.req_name);
                        });
                    const auto &parent_port = vulir::withSource(rule.source,inward ? "/from/port" : "/to/port",
                        [&]() -> const auto & {
                            return inward ? module.services.at(rule.req_name) :
                                (module.requests.contains(rule.serv_name) ? module.requests.at(rule.serv_name) : module.services.at(rule.serv_name));
                        });
                    auto shape = inward ? destination.wildcard_dims : source.wildcard_dims;
                    shape.insert(shape.end(), child_port.port_dims.begin(), child_port.port_dims.end());
                    if (shape != parent_port.port_dims)
                        vulir::withEndpoints(rule.source,[&] {
                            throw VulException("Transaction boundary shape mismatch at " + module.concatInstancePath("::", true));
                        });
                    uint32_t base = (inward ? destination.wildcard : source.wildcard) * child_port.array_size;
                    for (uint32_t p = 0; p < child_port.array_size; ++p) {
                        auto slot = conn;
                        slot.req_port_index = inward ? base + p : p;
                        slot.serv_port_index = inward ? p : base + p;
                        module.concrete_connections.push_back(std::move(slot));
                    }
                } else module.concrete_connections.push_back(std::move(conn));
            }
        }
    }
}

vector<ModuleDefinition> groupModuleDefinitions(const shared_ptr<VulStaticModuleInstance> &root) {
    vector<ModuleDefinition> definitions;
    struct Variants {
        // Private children from different implementations may share both path and parameters.
        std::map<std::tuple<vulcomponent::DefinitionId, string>, size_t> by_parameters;
        size_t next_suffix = 0;
    };
    std::map<vector<string>, Variants> by_path;
    size_t next_index = 0;
    // Equal implementations and parameters at one declaration give identical subtrees. Preorder keeps
    // relative child offsets constant even when other variants have different sizes.
    auto visit = [&](auto &self, const shared_ptr<VulStaticModuleInstance> &node) -> void {
        node->preorder_index = next_index++;
        auto &variants = by_path[node->normalizedInstancePath()];
        // The parent can specialize an inferred ASYNC port or a clock ratio
        // even when two instances have identical local parameters.
        string binding = std::to_string(node->clock_id) + (node->clockBoundary() ? "b" : "");
        for (const auto &[name, port] : node->async_ports)
            binding += "|" + name + ":" + port.type.toString() + ":" + std::to_string(port.width);
        auto [entry, inserted] = variants.by_parameters.emplace(
            std::make_tuple(node->definition->id, binding), definitions.size());
        if (inserted) {
            // A sibling can legally be named e.g. "lane__v1". Leave its name
            // and RTL output path available when assigning variant suffixes.
            do {
                node->definition_variant = variants.next_suffix++;
            } while (node->definition_variant &&
                     node->requireParent()->instances.contains(node->instance_decl_name + node->definitionSuffix()));
            definitions.emplace_back();
        } else {
            node->definition_variant = definitions[entry->second].instances.front()->definition_variant;
        }
        definitions[entry->second].instances.push_back(node);
        for (const auto &child : node->children) self(self, child);
    };
    visit(visit, root);
    return definitions;
}
