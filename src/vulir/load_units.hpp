#pragma once
#include "commands.hpp"
namespace vulir {
struct LoadedUnitMap {
    string sourceKey, module;
    IdMap ids, slots;
    string hostSourceKey; // Optional opaque key supplied by the host.
};
} // namespace vulir
