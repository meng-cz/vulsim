#pragma once

#include "project.h"
#include "vulir/emission.hpp"

// Extraction directories and cold generator stages disappear after the build.
// Preserve the actual VUL read by the parser, including per-specialization
// interfaces. Directory packages keep pointing to their editable source.
class ComponentDebugSources {
    std::map<string,string> paths;
public:
    ComponentDebugSources(const VulStaticProject &project, const std::filesystem::path &out) {
        namespace fs = std::filesystem;
        for (const auto &[source,relative] : project.component_debug_sources) {
            auto dest = fs::absolute(vulir::outputPath(out / "component-debug", relative));
            dest += ".src";
            fs::create_directories(dest.parent_path());
            fs::copy_file(source,dest);
            paths.emplace(source,dest.string());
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
