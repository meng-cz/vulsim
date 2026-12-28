#pragma once

#include "validation.hpp"
#include "emission_project.hpp"
#include "module/instance.hpp"
#include "vulir/emission.hpp"

namespace vulir::statics {
using Nodes = std::vector<std::shared_ptr<VulStaticModuleInstance>>;
void assembleDefinitions(const StaticProject &, VulEmissionProject &, const Nodes &);
void assembleTree(const StaticProject &, VulEmissionProject &, const Nodes &);
void assembleInputs(const StaticProject &, const Blobs &, VulEmissionProject &, const Nodes &,
                    const std::filesystem::path &);
} // namespace vulir::statics
