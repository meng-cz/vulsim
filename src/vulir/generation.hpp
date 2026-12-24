#pragma once

#include "project.hpp"

namespace vulir::detail {
using Emitter = void (*)(VulStaticProject &, const std::filesystem::path &, const BuildOptions &);
GeneratedFiles generate(const Project &, BuildOptions, VulComponentBackend, Emitter);
} // namespace vulir::detail
