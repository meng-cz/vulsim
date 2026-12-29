#pragma once

#include "vulir/diagnostic.hpp"
#include "vulir/input.hpp"

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>

namespace vulir::binding { struct Identity; }
namespace vulcpp {
// Resolved project search boundaries. No backend, specialization state or
// executable component providers are needed to read a project.
struct Search {
    std::map<std::string, std::vector<std::filesystem::path>> candidates;
    std::set<std::filesystem::path> directories;
    std::filesystem::path cache;
    std::vector<std::string> headers;
    std::vector<vulir::Import> imports;
    std::function<void(const std::filesystem::path &)> validate_top;
};

// Successful results own the complete document and its source environment.
// No borrowed unit, provider or deferred filesystem lookup escapes conversion.
struct ConversionResult {
    vulir::Diagnostic status;
    std::optional<vulir::Design> value;
    bool ok() const noexcept { return status.ok(); }
};

// Infer the role by extension, treating interface.vul as a component interface.
// Explicit roles must be Module, Interface, Header or Harness.
ConversionResult convertUnit(const std::filesystem::path &file,
                             std::optional<vulir::FileRole> role = {});

// A manifest supplies the name and read mode independently of the filename.
ConversionResult convertPackageUnit(const std::filesystem::path &, const vulir::binding::Identity &);

// Read the entry and every local module, without binding external imports.
ConversionResult convertProject(const std::string &project_dir, const std::string &top_file_path,
                                const std::string &main_file_path, Search search = {});
} // namespace vulcpp
