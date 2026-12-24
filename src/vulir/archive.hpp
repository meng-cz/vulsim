#pragma once

#include "component/generator.hpp"

namespace vulir::detail {
// One build owns this table. Keys are scoped to a provider and a role,
// independent of transient extraction and generator directories.
struct Archive {
    bool offline = false;
    std::size_t describe = 0, generate = 0, cacheHits = 0;
    vulcomponent::Index packages;
    std::map<string, Design> units;
    std::map<string, string> generated;
    std::map<std::filesystem::path, string> interfaces;
    std::map<string, std::filesystem::path> sources;
    std::map<string, string> resourceSources;
};
}
