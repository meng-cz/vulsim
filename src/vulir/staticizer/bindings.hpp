#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace vulir {
struct BuildOptions;

// The selected source can disappear when analysis unwinds. Retain its bytes
// only on request and let the host publish them on an IR_PROVIDER failure.
struct MissingUnit {
    bool header = false;
    std::string bytes, request;
    const char *artifact() const { return header ? "unit.uh" : "unit.vul"; }
    void publish(const std::filesystem::path &destination) const;
};

// Install an exclusive data-only package provider. Preserve any host generation
// token while checking the supplied bindings for changes during capture.
void bindPackageUnits(BuildOptions &, const std::vector<std::string> &paths,
                      std::shared_ptr<MissingUnit> missing = {});
} // namespace vulir
