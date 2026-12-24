#pragma once

#include "input.hpp"
#include "module/declaration.hpp"
#include "module/harness.hpp"

struct VulStaticProject;

namespace vulir {
VulBoundModule bindModule(UnitView, const std::unordered_map<string, string> &globals,
                         const VulBindingContext &binding, bool preview = false,
                         optional<UnitView> external = {});
vector<VulParameterSchema> parameterSchema(UnitView);
vector<string> unconditionalChildren(const Unit &);

VulArguments bindTopArguments(optional<UnitView>, const vector<Binding> &, VulStaticProject &, bool trace_bindings);
VulStaticTestHarnessModule bindHarness(UnitView, const VulStaticProject &);
} // namespace vulir
