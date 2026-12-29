#pragma once

// Producer convenience header. Offline readers and generators need no Core API.
#include "snapshot.hpp"
#include "static.hpp"

namespace vulir {
// Publish only after independent readback and successful trial generation.
StaticSnapshot freezeStatic(Revision, BuildOptions);
StaticSnapshot freezeStatic(Revision);
} // namespace vulir
