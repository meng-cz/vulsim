// Copyright (c) 2025 Meng Chengzhen, in Shandong University
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "project_parser.hpp"
#include "reader.hpp"
#include "errormsg.hpp"
#include "module_parser.hpp"
#include "test_parser.hpp"
#include "source_files.hpp"
#include "../cppparse.hpp"
#include "../stringop.hpp"
#include "../toposort.hpp"

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <optional>
#include <memory>
#include <unordered_map>
#include <unordered_set>

using namespace cppparse;
using namespace stringop;

namespace vulcpp {
using Dependencies = std::map<std::filesystem::path, vector<std::filesystem::path>>;

static bool isHeaderSourceFile(const std::filesystem::path &p) {
    return vulsource::hasExtension(p, vulsource::HeaderExtension);
}

static string pathInHeaderDirKey(
    const std::filesystem::path &p,
    const std::filesystem::path &header_dir_canon
) {
    using namespace std::filesystem;
    path canon = canonical(p);
    path rel = relative(canon, header_dir_canon);
    if (rel.empty()) {
        return "";
    }
    for (const auto &part : rel) {
        if (part == "..") {
            return "";
        }
    }
    return rel.generic_string();
}

static vector<string> scanHeaderIncludes(const std::filesystem::path &header_file) {
    vector<string> out;
    vector<string> code_lines = stripComments(readFileLines(header_file.string())).lines;
    const string prefix = "#include";

    for (const auto &line_raw : code_lines) {
        string line = trim(line_raw);
        if (line.rfind(prefix, 0) != 0) {
            continue;
        }

        size_t open_pos = line.find_first_of("\"<", prefix.size());
        if (open_pos == string::npos) {
            continue;
        }
        char open = line[open_pos];
        char close = (open == '"') ? '"' : '>';
        size_t close_pos = line.find(close, open_pos + 1);
        if (close_pos == string::npos || close_pos <= open_pos + 1) {
            continue;
        }

        string included = trim(line.substr(open_pos + 1, close_pos - open_pos - 1));
        if (!included.empty()) {
            out.push_back(std::move(included));
        }
    }
    return out;
}

static vector<std::filesystem::path> collectHeaderParseOrder(
    const std::filesystem::path &header_dir, const Search &imports, Dependencies &dependencies
) {
    using namespace std::filesystem;

    path header_dir_canon = canonical(header_dir);
    unordered_set<string> all_items;
    unordered_map<string, path> item_to_path;

    for (auto it = recursive_directory_iterator(header_dir_canon); it != recursive_directory_iterator(); ++it) {
        const auto &entry = *it;
        if (imports.directories.contains(entry.path())) {
            it.disable_recursion_pending();
            continue;
        }
        if (entry.is_regular_file() && vulsource::isLegacyHeader(entry.path())) {
            vulsource::requireExtension(entry.path(), vulsource::HeaderExtension, "Global header");
        }
        if (!entry.is_regular_file() || !isHeaderSourceFile(entry.path())) {
            continue;
        }
        string key = pathInHeaderDirKey(entry.path(), header_dir_canon);
        if (key.empty()) {
            continue;
        }
        all_items.insert(key);
        item_to_path[key] = entry.path();
    }

    unordered_map<string, unordered_set<string>> edges_former_to_latter;
    for (const auto &[key, file_path] : item_to_path) {
        for (const auto &included_raw : scanHeaderIncludes(file_path)) {
            vector<path> candidates;
            path included_path(included_raw);
            if (included_path.is_absolute()) {
                candidates.push_back(included_path);
            } else {
                candidates.push_back(file_path.parent_path() / included_path);
                candidates.push_back(header_dir_canon / included_path);
            }

            string included_key;
            for (const auto &candidate : candidates) {
                std::error_code ec;
                if (!exists(candidate, ec) || !is_regular_file(candidate, ec) || !isHeaderSourceFile(candidate)) {
                    continue;
                }
                string maybe_key = pathInHeaderDirKey(candidate, header_dir_canon);
                if (!maybe_key.empty() && all_items.find(maybe_key) != all_items.end()) {
                    included_key = maybe_key;
                    break;
                }
            }
            if (!included_key.empty()) {
                if (edges_former_to_latter[included_key].insert(key).second)
                    dependencies[file_path].push_back(item_to_path.at(included_key));
            }
        }
    }

    vector<string> loop_nodes;
    auto sorted_keys = topologicalSort(all_items, edges_former_to_latter, loop_nodes);
    if (!sorted_keys) {
        string err = "Cycle detected in header include graph:";
        std::sort(loop_nodes.begin(), loop_nodes.end());
        for (const auto &node : loop_nodes) {
            err += "\n  " + node;
        }
        throw VulException(err);
    }

    vector<path> out;
    out.reserve(sorted_keys->size());
    for (const auto &key : *sorted_keys) {
        out.push_back(item_to_path.at(key));
    }
    return out;
}

static vector<std::filesystem::path> projectHeaderFiles(
    const std::filesystem::path &proj_dir, const Search &imports, Dependencies &dependencies
) {
    using namespace std::filesystem;

    const path header_dir = proj_dir / "header";
    const path header_uh = proj_dir / ("header" + string(vulsource::HeaderExtension));
    const bool has_header_dir = exists(header_dir) && is_directory(header_dir);
    const bool has_header_uh = is_regular_file(header_uh);

    for (const auto &old_name : {"header.hpp", "header.h"}) {
        const path old_header = proj_dir / old_name;
        if (is_regular_file(old_header)) {
            vulsource::requireExtension(old_header, vulsource::HeaderExtension, "Global header");
        }
    }
    if (has_header_dir && has_header_uh) {
        throw VulException("Both header directory and single-header file exist in project root; keep only one header system");
    }
    if (has_header_dir) return collectHeaderParseOrder(header_dir, imports, dependencies);
    if (has_header_uh) return {header_uh};
    return {};
}

namespace {
// Keep one unit under construction outside the project. Only complete
// operations cross the same format gate used by in-memory editors.
void submit(Project &project, const vulir::VulOperation &operation) {
    auto result = project.execute(operation);
    if (!result.ok()) vulir::raiseDiagnostic(std::move(result.status));
}

struct Loader {
    Project &project;
    vulir::Environment environment;

    string add(const string &name, const std::filesystem::path &file, vulir::FileRole role,
               vector<string> dependencies = {}) {
        vulir::Design part;
        auto &unit = readUnit(part, name, file, role, false, project.document().units.size() + 1);
        unit.dependencies = std::move(dependencies);
        const auto id = unit.id;
        for (auto &slot : part.document.imports) submit(project, vulir::AddImport{std::move(slot)});
        vulir::AddUnit add{std::move(unit)};
        add.origins = std::move(part.document.origins);
        submit(project, add);
        environment.sources.merge(part.environment.sources);
        environment.assets.merge(part.environment.assets);
        return id;
    }

    void headers(const vector<std::filesystem::path> &headers, const vector<string> &extra_headers,
                 const Dependencies &dependencies) {
        std::map<std::filesystem::path, string> ids;
        auto read = [&](const std::filesystem::path &path) {
            vulsource::requireExtension(path, vulsource::HeaderExtension, "Header");
            auto canonical = std::filesystem::canonical(path);
            if (ids.contains(canonical)) return;
            vector<string> requires_ids;
            if (auto it = dependencies.find(path); it != dependencies.end())
                for (const auto &dependency : it->second)
                    requires_ids.push_back(ids.at(std::filesystem::canonical(dependency)));
            ids.emplace(std::move(canonical), add({}, path, vulir::FileRole::Header, std::move(requires_ids)));
        };
        for (const auto &file : headers) read(file);
        for (const auto &file : extra_headers) read(file);
    }

    void finish() {
        submit(project, vulir::SetEnvironment{std::move(environment)});
        project.clearHistory(); // loading establishes the initial undo baseline
    }
};
} // namespace

void readHeaders(Project &project, const vector<std::filesystem::path> &headers,
                 const vector<string> &extra_headers) {
    Loader loader{project, project.design().environment};
    loader.headers(headers, extra_headers, {});
    loader.finish();
}

Project readProject(const string &project_dir, const string &top_file_path,
                    const string &main_file_path, Search imports) {
    Project project;
    Loader loader{project, {}};
    for (auto &slot : imports.imports) submit(project, vulir::AddImport{std::move(slot)});
    using namespace std::filesystem;

    if (!main_file_path.empty()) {
        vulsource::requireExtension(main_file_path, vulsource::TestExtension, "Test Main");
    }
    if (!top_file_path.empty()) {
        vulsource::requireExtension(top_file_path, vulsource::ModuleExtension, "Top module");
    }

    path main_path;
    string scanned_top_module_path;
    string scanned_project_dir_path;
    if (!main_file_path.empty()) {
        main_path = path(main_file_path);
        if (!exists(main_path) || !is_regular_file(main_path)) {
            throw VulException("Main file does not exist or is not a regular file: " + main_file_path);
        }
        std::tie(scanned_top_module_path, scanned_project_dir_path) = scanTestModuleBindingPaths(main_path.string());
    }

    auto resolve_from_main = [&](const string &raw_path, const string &field_name) -> path {
        if (raw_path.empty()) {
            return {};
        }
        path p(raw_path);
        if (p.is_absolute()) {
            return p.lexically_normal();
        }
        if (main_path.empty()) {
            throw VulException(field_name + " in TestMain requires a main file");
        }
        return (main_path.parent_path() / p).lexically_normal();
    };

    path top_path;
    if (!top_file_path.empty()) {
        top_path = path(top_file_path);
    } else if (!scanned_top_module_path.empty()) {
        top_path = resolve_from_main(scanned_top_module_path, "TOP");
    }
    if (top_path.empty()) {
        throw VulException("Top module path is not specified. Use -t/--top or TOP(...) in TestMain.");
    }
    vulsource::requireExtension(top_path, vulsource::ModuleExtension, "Top module");
    if (!exists(top_path) || !is_regular_file(top_path)) {
        throw VulException("Top file does not exist or is not a regular file: " + top_path.string());
    }

    vector<path> project_candidates;
    if (!project_dir.empty()) project_candidates.emplace_back(project_dir);
    if (!scanned_project_dir_path.empty()) {
        project_candidates.push_back(resolve_from_main(scanned_project_dir_path, "PROJECT"));
    }
    const string top_project_path = scanModuleProjectPath(top_path.string());
    if (!top_project_path.empty()) {
        project_candidates.push_back((top_path.parent_path() / path(top_project_path)).lexically_normal());
    }
    project_candidates.push_back(top_path.has_parent_path() ? top_path.parent_path() : path("."));

    path proj_dir;
    vector<path> header_files;
    Dependencies dependencies;
    for (const auto &candidate : project_candidates) {
        std::error_code ec;
        if (!is_directory(candidate, ec)) continue;
        // Retain the highest-priority existing directory if no headers are found.
        if (proj_dir.empty()) proj_dir = candidate;
        header_files = projectHeaderFiles(candidate, imports, dependencies);
        if (!header_files.empty()) {
            proj_dir = candidate;
            break;
        }
    }
    if (header_files.empty() && imports.headers.empty()) {
        std::cerr << "Warning: No project header found; skipping header parsing. Searched:";
        for (const auto &candidate : project_candidates) std::cerr << "\n  " << candidate.string();
        std::cerr << std::endl;
    }
    loader.environment.project_dir = proj_dir.lexically_normal().string();

    loader.headers(header_files, imports.headers, dependencies);
    // A standalone top with no component imports need not walk the tree.
    struct ModuleFiles {
        vector<path> sources;
        path legacy; // First migration hint, ignored if a .vul exists.
    };
    using ModuleIndex = unordered_map<string, ModuleFiles>;
    auto rejectCollision = [](const Search &imports, const path &source) {
        const auto match = imports.candidates.find(source.stem().string());
        if (match != imports.candidates.end())
            throw VulException("Component module " + match->first + " conflicts with project module: " +
                               source.string() + " and " + match->second.front().string());
    };
    if (imports.validate_top) imports.validate_top(top_path);
    imports.validate_top = {};
    const bool check_conflicts = !imports.candidates.empty();
    if (check_conflicts) rejectCollision(imports, top_path);
    auto projectSources = [proj_dir, imports = std::move(imports), rejectCollision,
                           project_sources = std::optional<ModuleIndex>{}]() mutable -> const ModuleIndex & {
        if (project_sources) return *project_sources;
        auto &index = project_sources.emplace();
        const auto root = canonical(proj_dir);
        const auto cache = imports.cache.empty() ? path{} : weakly_canonical(absolute(imports.cache));
        for (auto it = recursive_directory_iterator(root); it != recursive_directory_iterator(); ++it) {
            const auto &entry = *it;
            if (entry.is_directory()) {
                if (imports.directories.contains(entry.path()) || entry.path() == cache) it.disable_recursion_pending();
                continue;
            }
            const auto &file = entry.path();
            const auto ext = file.extension();
            const bool module = ext == vulsource::ModuleExtension;
            if (!module && ext != ".h" && ext != ".hpp" && ext != ".cpp") continue;
            if (!entry.is_regular_file()) continue;
            const auto name = file.stem().string();
            if (auto match = imports.candidates.find(name); match != imports.candidates.end() &&
                std::find(match->second.begin(), match->second.end(), file) != match->second.end()) continue;
            auto &files = index[name];
            if (module) {
                auto &source = files.sources.emplace_back(proj_dir / file.lexically_relative(root));
                if (!imports.candidates.empty()) rejectCollision(imports, source);
            } else if (files.legacy.empty()) {
                files.legacy = proj_dir / file.lexically_relative(root);
            }
        }
        return index;
    };
    // Component name collisions apply even to unused modules.
    if (check_conflicts) projectSources();

    auto find_module_file = [projectSources = std::move(projectSources)](const string &name) mutable -> std::optional<path> {
        const auto &index = projectSources();
        auto found = index.find(name);
        if (found == index.end()) return std::nullopt;
        const auto &files = found->second;
        if (files.sources.empty()) {
            vulsource::requireExtension(files.legacy, vulsource::ModuleExtension, "Module");
            return std::nullopt;
        }
        // Unused duplicates are legal. Report every path in traversal order on lookup.
        if (files.sources.size() > 1) {
            string message = "Error: Multiple files found for module " + name + ":";
            for (const auto &file : files.sources) message += "\n  " + file.string();
            throw VulException(message);
        }
        return files.sources.front();
    };

    const auto top = top_path.stem().string();
    loader.add(top, top_path, vulir::FileRole::Module);
    std::optional<string> harness;
    if (!main_path.empty()) harness = loader.add({}, main_path, vulir::FileRole::Harness);
    submit(project, vulir::SelectTop{top, std::move(harness)});
    loader.finish();

    // Unused duplicates, closed branches and unselected versions must not
    // trigger project searches. Each requested module is read only once.
    // The provider owns immutable external definitions. Builds copy the
    // callback, so keep a common cache scoped to this one input project.
    auto lookup = [find_module_file = std::move(find_module_file),
                   children = std::make_shared<std::map<string, vulir::Design>>()]
                  (const string &name) mutable -> std::optional<vulir::UnitView> {
        auto it = children->find(name);
        if (it == children->end()) {
            auto path = find_module_file(name);
            if (!path) return std::nullopt;
            vulir::Design child;
            readUnit(child, name, *path, vulir::FileRole::Module);
            it = children->emplace(name, std::move(child)).first;
        }
        const auto &child = it->second;
        return vulir::UnitView{child.document.units.front(), child.environment};
    };
    project.setLookup(std::move(lookup));
    return project;
}
} // namespace vulcpp
