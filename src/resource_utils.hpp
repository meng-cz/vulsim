#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <system_error>

#include "errormsg.hpp"
#include "module/resources.hpp"
#include "vulir/emit_options.hpp"
#include <fstream>

namespace vulresource {

// Resolve a project resource by filename. Resources are searched recursively;
// the match closest to the project root wins. Lexical ordering makes matches
// at the same depth deterministic across filesystems.
inline std::filesystem::path findShallowestProjectResource(
    const std::filesystem::path &project_dir,
    const std::filesystem::path &resource
) {
    if (resource.has_parent_path()) return project_dir / resource;
    const auto filename = resource.filename();
    if (filename.empty()) {
        throw VulException("Resource path does not name a file: " + resource.string());
    }

    std::optional<std::filesystem::path> best;
    std::size_t best_depth = 0;
    std::string best_relative;
    std::error_code ec;
    std::filesystem::recursive_directory_iterator it(project_dir, ec), end;
    if (ec) {
        throw VulException("Failed to search project resources under " + project_dir.string() +
                           ": " + ec.message());
    }
    while (it != end) {
        if (!it->is_regular_file(ec)) {
            if (ec) {
                throw VulException("Failed while inspecting project resource " +
                                   it->path().string() + ": " + ec.message());
            }
        } else if (it->path().filename() == filename) {
            const auto relative = std::filesystem::relative(it->path(), project_dir, ec);
            if (ec) {
                throw VulException("Failed to resolve project resource path " + it->path().string() +
                                   ": " + ec.message());
            }
            std::size_t depth = 0;
            const auto parent = relative.parent_path();
            for (const auto &part : parent) {
                (void)part;
                ++depth;
            }
            const std::string relative_text = relative.generic_string();
            if (!best || depth < best_depth ||
                (depth == best_depth && relative_text < best_relative)) {
                best = it->path();
                best_depth = depth;
                best_relative = relative_text;
            }
        }
        it.increment(ec);
        if (ec) {
            throw VulException("Failed while searching project resources under " +
                               project_dir.string() + ": " + ec.message());
        }
    }

    if (!best) {
        throw VulException("Resource file '" + filename.string() +
                           "' was not found recursively under project directory: " +
                           project_dir.string());
    }
    return *best;
}

inline void write(const VulResource &data, const std::filesystem::path &root, const string &suffix = {}) {
    namespace fs = std::filesystem;
    const auto destination = vulir::outputPath(root, data.output + suffix);
    fs::create_directories(destination.parent_path());
    if (fs::exists(destination)) throw VulException("Conflicting output " + data.output);
    std::ofstream output;
    output.exceptions(std::ios::badbit | std::ios::failbit);
    output.open(destination, std::ios::binary);
    output << data.bytes;
    output.close();
    if (data.executable) fs::permissions(destination, fs::perms::owner_exec, fs::perm_options::add);
}

} // namespace vulresource
