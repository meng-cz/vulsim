#pragma once

#include "types/argument_expressions.hpp"
#include "vulir/input.hpp"
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace vulcomponent {
std::string digest(std::string_view bytes);

struct Metadata;
struct BuildTarget {
    std::string backend = "sim";
    std::string route = "native";
    std::string vendor = "generic";
    std::string family = "generic";
    bool release = false;
};

struct GeneratorOptions {
    std::vector<std::string> trust;
    std::filesystem::path cache, sdk;
    int timeout = 30; // seconds
};

struct Dependency {
    std::string module, version, digest;
};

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
    std::string id, kind, when_expr;
    std::map<std::string, std::string> parameters, ports;
    std::shared_ptr<const Metadata> metadata;
    std::vector<Condition> when;
    std::filesystem::path source;
    Files files;
    bool auto_discover = false;
    std::vector<std::filesystem::path> private_modules;
    std::string rtl_module;
};

struct Package {
    std::string module;
    std::string version, digest, closure_digest;
    bool single_file = false;
    bool legacy = false;
    bool dynamic_interface = false;
    std::filesystem::path interface_file;
    std::vector<std::filesystem::path> interface_headers;
    std::map<std::string, Dependency> dependencies;
    std::shared_ptr<const Metadata> metadata;
    // A specialized artifact gets its own resource directory and may outlive
    // the generator session while the backends consume the static project.
    std::string artifact_key;
    std::shared_ptr<const std::filesystem::path> staging;
    std::filesystem::path origin;
    std::filesystem::path root;
    std::vector<Implementation> simulation;
    std::vector<Implementation> rtl;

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

// Private files belong only to the selected implementation. Reading a
// package unit is delegated by the driver, never hardwired to a parser.
using PackageReader = std::function<vulir::Design(const std::string &, const std::filesystem::path &,
                                                  vulir::FileRole, const Selection *)>;

using Index = std::map<std::string, std::shared_ptr<const Package>>;
using Extractions = std::vector<std::shared_ptr<const std::filesystem::path>>;
// Ordered candidates, indexed before parsing the design. Only selected packages
// are expanded into the project's Index.
struct Imports {
    Imports() = default;
    Imports(const std::vector<std::string> &packages, const std::vector<std::string> &libraries);

    // Logical bindings for the component and library roots indexed below.
    std::map<std::string, std::string> slots;
    std::map<std::string, std::vector<std::filesystem::path>> candidates;
    std::set<std::filesystem::path> directories;
    BuildTarget target;
    GeneratorOptions options;
    std::filesystem::path report;
    std::vector<std::string> headers;
    std::string test_component;
    std::string test_instance;
    VulArgumentExpressions bindings;
    std::shared_ptr<const Package> load(const std::string &module, Extractions &extractions) const;
    void loadClosure(const std::string &name, Index &packages, Extractions &extractions) const;
    void validateTop(const std::filesystem::path &top) const;
    void validateOutputPath(const std::filesystem::path &output) const;
};

void validateImplementation(const Package &, const Implementation &);

} // namespace vulcomponent
