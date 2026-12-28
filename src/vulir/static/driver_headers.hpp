#pragma once

#include <filesystem>
#include <set>
#include <string>

struct VulStaticProject;
namespace vulir {
struct BuildOptions;
namespace statics {
// Materialize only the driver's active private includes under their output
// names. The caller has already staged the selected compilation units.
std::set<std::string> captureDriverHeaders(const VulStaticProject &, const BuildOptions &,
                                         const std::filesystem::path &stage, bool sim,
                                         const std::set<std::string> &runtime);
} // namespace statics
} // namespace vulir
