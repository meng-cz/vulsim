#pragma once

#include "types/argument_expressions.hpp"
#include "vulir/input.hpp"
#include "vulir/target.hpp"
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include <type_traits>

namespace vulcomponent {
std::string digest(std::string_view bytes);

struct Metadata;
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
    // Live ZIP input only. The package identity is the digest of its extracted tree.
    std::string archive_digest;

    Files selectedFiles(const std::set<const Implementation *> &used) const;

    std::filesystem::path outputPath() const;
    std::filesystem::path simulationResourcePath(const std::string &resource) const;
    void copyFiles(const Files &files, const std::filesystem::path &output) const;
};

// Shared by the selected root and its private simulation hierarchy.
struct Selection {
    std::shared_ptr<const Package> package;
    const Implementation &implementation;
    std::string semanticKey; // For generated implementations and their private units.
    std::filesystem::path resolveSimulationFile(
        const std::filesystem::path &module_source, const std::string &name
    ) const;
};

// Private files belong only to the selected implementation. Reading a
// package unit is delegated by the driver, never hardwired to a parser.
struct PackageRequest {
    const Package &package;
    const std::string &name;
    const std::filesystem::path &file; // Byte source, possibly in a temporary directory.
    vulir::FileRole role;
    const Selection *owner;
    std::string logicalPath, semanticKey;
};

// Preserve four-argument text readers, including the preview convention that
// disables simulation includes. Data providers also receive the logical identity.
class PackageReader {
    using Legacy = std::function<vulir::Design(const std::string &, const std::filesystem::path &,
                                                vulir::FileRole, const Selection *)>;
    Legacy legacy;
    std::function<vulir::Design(const PackageRequest &)> provider;
public:
    PackageReader() = default;
    template<class F> requires (!std::is_same_v<F, PackageReader>) && std::is_constructible_v<Legacy, F>
    PackageReader(F reader) : legacy(std::move(reader)) {}
    template<class F> requires std::is_invocable_r_v<vulir::Design, F, const PackageRequest &>
        && (!std::is_same_v<F, PackageReader>) && (!std::is_constructible_v<Legacy, F>)
    PackageReader(F reader) : provider(std::move(reader)) {}
    explicit operator bool() const { return bool(provider) || bool(legacy); }
    vulir::Design operator()(const std::string &name, const std::filesystem::path &file,
                             vulir::FileRole role, const Selection *model) const {
        return legacy(name,file,role,model);
    }
    vulir::Design operator()(const PackageRequest &r) const {
        if (provider) return provider(r);
        return legacy(r.name,r.file,r.role,r.role == vulir::FileRole::Preview ? nullptr : r.owner);
    }
};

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
