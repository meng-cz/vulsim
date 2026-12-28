#pragma once

#include "emission_project.hpp"
#include "resource_utils.hpp"
#include "vulir/emission.hpp"

// Extraction directories and cold generator stages disappear after the build.
// Preserve the actual VUL read by the parser, including per-specialization
// interfaces. Directory packages keep pointing to their editable source.
class ComponentDebugSources {
    std::map<string,string> paths;
public:
    ComponentDebugSources(const VulEmissionProject &project, const std::filesystem::path &out) {
        namespace fs = std::filesystem;
        for (const auto &[source,file] : project.component_debug_sources) {
            const auto root = out / "component-debug";
            vulresource::write(file, root, ".src");
            paths.emplace(source, fs::absolute(root / (file.output + ".src")).string());
        }
    }

    void remap(VulDebugLoc &loc) const {
        if (auto it = paths.find(loc.file); it != paths.end()) loc.file = it->second;
    }
    void remap(VulDebugLocs &locs) const {
        if (!paths.empty()) for (auto &loc : locs) remap(loc);
    }
    void remap(VulDebugLines &lines) const {
        if (!paths.empty()) for (auto &line : lines) remap(line.source);
    }
};
