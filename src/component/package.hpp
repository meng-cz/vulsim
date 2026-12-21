#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace vulcomponent {

struct Files {
    std::vector<std::filesystem::path> sources;
    std::vector<std::filesystem::path> support; // Headers and explicitly listed ROM data.
};

struct Condition {
    std::string parameter;
    std::string op;
    std::int64_t value;
    bool matches(std::int64_t actual) const;
};

struct Implementation {
    std::vector<Condition> when;
    std::filesystem::path source;
    Files files;
    bool auto_discover = false;
    std::vector<std::filesystem::path> private_modules;
    std::string rtl_module;
};

struct Package {
    std::string module;
    std::filesystem::path origin;
    std::filesystem::path root;
    std::vector<Implementation> simulation;
    std::vector<Implementation> rtl;

    const Implementation &select(bool for_simulation, const std::map<std::string, std::int64_t> &parameters,
                                 const std::string &instance) const;
    Files selectedFiles(const std::set<const Implementation *> &used) const;

    std::filesystem::path outputPath() const;
    std::filesystem::path simulationResourcePath(const std::string &resource) const;
    void copyFiles(const Files &files, const std::filesystem::path &output) const;
};

// Shared by the selected root and its private simulation hierarchy.
struct Selection {
    std::shared_ptr<const Package> package;
    const Implementation &implementation;
    std::filesystem::path resolveSimulationFile(
        const std::filesystem::path &module_source, const std::string &name
    ) const;
};

using Index = std::map<std::string, std::shared_ptr<const Package>>;
using Extractions = std::vector<std::shared_ptr<const std::filesystem::path>>;
// Ordered candidates, indexed before parsing the design. Only selected packages
// are expanded into the project's Index.
struct Imports {
    Imports() = default;
    Imports(const std::vector<std::string> &packages, const std::vector<std::string> &libraries);

    std::map<std::string, std::vector<std::filesystem::path>> candidates;
    std::set<std::filesystem::path> directories;
    std::shared_ptr<const Package> load(const std::string &module, Extractions &extractions) const;
    void validateTop(const std::filesystem::path &top) const;
    void validateOutputPath(const std::filesystem::path &output) const;
};

} // namespace vulcomponent
