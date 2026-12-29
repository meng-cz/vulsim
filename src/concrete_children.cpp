#include "instance_graph.h"
#include "module/instance.hpp"
#include "errormsg.hpp"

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
