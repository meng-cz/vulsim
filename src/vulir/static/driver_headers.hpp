#pragma once

#include "concrete.hpp"

#include <filesystem>
#include <set>
#include <string>

struct VulStaticProject;
namespace vulir {
struct BuildOptions;
namespace statics {
// Materialize only the driver's active private includes under their output
// names. The caller has already staged the selected compilation units.
// Static capture also supplies its planned instances. Legacy snapshots
// only need to plan variants for simulation drivers with arrayed modules.
std::set<std::string> captureDriverHeaders(const VulStaticProject &, const BuildOptions &,
                                         const std::filesystem::path &stage, bool sim,
                                         const std::set<std::string> &runtime,
                                         const Json *instances = nullptr);
} // namespace statics
} // namespace vulir
