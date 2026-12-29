#pragma once

#include <memory>
#include <vector>

struct VulStaticModuleInstance;

struct ModuleDefinition {
    std::vector<std::shared_ptr<VulStaticModuleInstance>> instances;
};

// Group by the validated variant and canonical path in instance preorder.
std::vector<ModuleDefinition> groupModuleDefinitions(const std::shared_ptr<VulStaticModuleInstance> &root);
