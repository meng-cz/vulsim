#pragma once
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

struct VulStaticModuleInstance;

// Short-lived index over the immutable physical children of one module.
class ConcreteChildIndex {
    std::unordered_map<std::string, std::shared_ptr<VulStaticModuleInstance>> nodes;
public:
    explicit ConcreteChildIndex(const VulStaticModuleInstance &parent);
    const std::shared_ptr<VulStaticModuleInstance> &at(const std::string &name) const;
};

// Concrete endpoints are shared by validation, scheduling and both generators.
void materializeLocalConnections(VulStaticModuleInstance &module);
void bindAsyncQueues(VulStaticModuleInstance &root, bool standalone = false);
void planClocks(VulStaticModuleInstance &root);
void materializeConcreteConnections(const std::shared_ptr<VulStaticModuleInstance> &root);

struct ModuleDefinition {
    std::vector<std::shared_ptr<VulStaticModuleInstance>> instances;
};

// Group by the validated variant and canonical path in instance preorder.
std::vector<ModuleDefinition> groupModuleDefinitions(const std::shared_ptr<VulStaticModuleInstance> &root);
