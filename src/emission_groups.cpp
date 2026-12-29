#include "emission/groups.hpp"
#include "module/instance.hpp"
#include "errormsg.hpp"

vector<ModuleDefinition> groupModuleDefinitions(const shared_ptr<VulStaticModuleInstance> &root) {
    vector<ModuleDefinition> definitions;
    std::map<std::pair<vector<string>,size_t>, size_t> groups;
    size_t next_index = 0;
    auto visit = [&](auto &self, const shared_ptr<VulStaticModuleInstance> &node) -> void {
        if (node->preorder_index != next_index++)
            throw VulException("Invalid static preorder at " + node->concatInstancePath("::"));
        auto [entry, inserted] = groups.emplace(
            std::make_pair(node->normalizedInstancePath(),node->definition_variant),definitions.size());
        if (inserted) definitions.emplace_back();
        definitions[entry->second].instances.push_back(node);
        for (const auto &child : node->children) self(self,child);
    };
    visit(visit,root);
    return definitions;
}
