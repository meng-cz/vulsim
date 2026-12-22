#pragma once
#include "module.h"

// Short-lived index over the immutable physical children of one module.
class ConcreteChildIndex {
    unordered_map<string, shared_ptr<VulStaticModuleInstance>> nodes;
public:
    explicit ConcreteChildIndex(const VulStaticModuleInstance &parent);
    const shared_ptr<VulStaticModuleInstance> &at(const string &name) const;
};

// Concrete endpoints are shared by validation, scheduling and both generators.
void materializeLocalConnections(VulStaticModuleInstance &module);
void bindAsyncQueues(VulStaticModuleInstance &root, bool standalone = false);
void planClocks(VulStaticModuleInstance &root);
void materializeConcreteConnections(const shared_ptr<VulStaticModuleInstance> &root);

struct ModuleDefinition {
    vector<shared_ptr<VulStaticModuleInstance>> instances;
};

vector<ModuleDefinition> groupModuleDefinitions(const shared_ptr<VulStaticModuleInstance> &root);
