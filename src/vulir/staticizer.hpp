#pragma once

#include "project.hpp"
#include "static/reader.hpp"

namespace vulir {
// Capture and validate the complete v1 package without running a backend.
StaticSnapshot captureStatic(Revision input, BuildOptions options = {});
} // namespace vulir
