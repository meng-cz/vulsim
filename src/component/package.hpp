#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace vulcomponent {

struct Imports {
    std::vector<std::string> packages;
    std::vector<std::string> libraries;
};

struct Files {
    std::vector<std::filesystem::path> sources;
    std::vector<std::filesystem::path> headers;
};

struct Package {
    std::string module;
    std::filesystem::path origin;
    std::filesystem::path root;
    std::filesystem::path simulation_source;
    Files simulation_cpp;

    std::optional<Files> rtl;

    std::filesystem::path outputPath() const;
    std::filesystem::path simulationResourcePath(const std::string &resource) const;
    std::filesystem::path resolveSimulationHeader(
        const std::filesystem::path &module_source, const std::string &include
    ) const;
    void copyFiles(const Files &files, const std::filesystem::path &output) const;
};

using Index = std::map<std::string, std::shared_ptr<const Package>>;
using Extractions = std::vector<std::shared_ptr<const std::filesystem::path>>;
Index load(const Imports &imports, Extractions &extractions);
void validateOutputPath(const Index &packages, const std::filesystem::path &output);

} // namespace vulcomponent
