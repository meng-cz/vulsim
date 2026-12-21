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

#include "module_parser.hpp"
#include "test_parser.hpp"
#include "source_files.hpp"
#include "../configexpr.hpp"
#include "../instance_graph.h"
#include "../cppparse.hpp"
#include "../stringop.hpp"
#include "../toposort.hpp"
#include "../validate.hpp"

#include <algorithm>
#include <assert.h>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <optional>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

using namespace cppparse;
using namespace stringop;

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
    const std::filesystem::path &header_dir, const vulcomponent::Imports &imports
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
                edges_former_to_latter[included_key].insert(key);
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

static bool sameHeaderType(const VulStaticBundle &first, const VulStaticBundle &second) {
    if (first.is_alias != second.is_alias || first.members.size() != second.members.size() ||
        first.enum_members.size() != second.enum_members.size())
        return false;

    for (size_t i = 0; i < first.members.size(); ++i) {
        const auto &left = first.members[i];
        const auto &right = second.members[i];
        if (left.name != right.name || left.type != right.type || left.dims != right.dims)
            return false;
    }

    uint64_t next_value = 0;
    for (size_t i = 0; i < first.enum_members.size(); ++i) {
        const auto &left = first.enum_members[i];
        const auto &right = second.enum_members[i];
        const auto left_value = left.has_value ? static_cast<uint64_t>(left.value) : next_value;
        const auto right_value = right.has_value ? static_cast<uint64_t>(right.value) : next_value;
        if (left.name != right.name || left_value != right_value)
            return false;
        next_value = left_value + 1;
    }
    return true;
}

void importGlobalHeaderModule(
    VulStaticProject &project,
    const VulTempModule &header_module
) {
    for (const auto& item : header_module.configs) {
        VulErrorContextGuard _err{"evaluating global header constant " + item.name};
        ConfigRealValue value = calculateConstexprValue(item.value, project.global_configlib);
        const auto [existing, inserted] = project.global_configlib.emplace(item.name, value);
        if (!inserted && existing->second != value)
            throw VulException("Conflicting global header constant '" + item.name +
                "': component value " + std::to_string(existing->second) +
                ", project value " + std::to_string(value));
    }
    for (const auto& item : header_module.bundles) {
        VulErrorContextGuard _err{"staticalizing global header bundle " + item.name};
        VulStaticBundle static_bundle = staticalizeBundle(item, project.global_configlib);
        const auto existing = std::find_if(project.global_bundlelib.begin(), project.global_bundlelib.end(),
            [&](const auto &bundle) { return bundle.name == item.name; });
        if (existing == project.global_bundlelib.end()) {
            project.global_bundlelib.push_back(std::move(static_bundle));
        } else if (!sameHeaderType(*existing, static_bundle)) {
            throw VulException("Conflicting global header type '" + item.name +
                "': component and project definitions differ");
        }
    }
    project.global_helper_codes.insert(
        project.global_helper_codes.end(),
        header_module.helper_codes.begin(),
        header_module.helper_codes.end()
    );
    project.global_helper_debug.insert(project.global_helper_debug.end(),
        header_module.helper_codes_debug.begin(), header_module.helper_codes_debug.end());
}

static vector<std::filesystem::path> projectHeaderFiles(
    const std::filesystem::path &proj_dir, const vulcomponent::Imports &imports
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
    if (has_header_dir) return collectHeaderParseOrder(header_dir, imports);
    if (has_header_uh) return {header_uh};
    return {};
}

static void parseProjectHeaders(VulStaticProject &project, const vector<std::filesystem::path> &header_files) {
    unordered_map<string, string> project_header_names;
    for (const auto &header_path : header_files) {
        VulErrorContextGuard _err{"parsing global header file " + header_path.string()};
        VulTempModule fake_module = parseTempModule(
            header_path.stem().string(),
            header_path.string(),
            &project_header_names,
            true
        );
        for (const auto &config : fake_module.configs) {
            const auto [existing, inserted] = project.global_names.emplace(config.name, "CONFIG");
            if (!inserted && existing->second != "CONFIG")
                throw VulException("Conflicting global header symbol '" + config.name +
                    "': component defines " + existing->second + ", project defines CONFIG");
        }
        for (const auto &bundle : fake_module.bundles) {
            const auto &kind = project_header_names.at(bundle.name);
            const auto [existing, inserted] = project.global_names.emplace(bundle.name, kind);
            if (!inserted && existing->second != kind)
                throw VulException("Conflicting global header symbol '" + bundle.name +
                    "': component defines " + existing->second + ", project defines " + kind);
        }
        importGlobalHeaderModule(project, fake_module);
    }
}

VulStaticProject parseVcppStaticProjectImpl(
    const string &project_dir,
    const string &top_file_path,
    const string &main_file_path,
    const vulcomponent::Imports &imports,
    VulComponentBackend component_backend
) {
    VulStaticProject project;

    using namespace std::filesystem;

    if (!main_file_path.empty()) {
        vulsource::requireExtension(main_file_path, vulsource::TestExtension, "Test Main");
    }
    if (!top_file_path.empty()) {
        vulsource::requireExtension(top_file_path, vulsource::ModuleExtension, "Top module");
    }
    bool is_sim = !main_file_path.empty();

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
    for (const auto &candidate : project_candidates) {
        std::error_code ec;
        if (!is_directory(candidate, ec)) continue;
        // Retain the highest-priority existing directory if no headers are found.
        if (proj_dir.empty()) proj_dir = candidate;
        header_files = projectHeaderFiles(candidate, imports);
        if (!header_files.empty()) {
            proj_dir = candidate;
            break;
        }
    }
    if (header_files.empty()) {
        std::cerr << "Warning: No project header found; skipping header parsing. Searched:";
        for (const auto &candidate : project_candidates) std::cerr << "\n  " << candidate.string();
        std::cerr << std::endl;
    }
    project.project_dir_path = proj_dir.lexically_normal().string();

    unordered_map<ModuleName, path> module_file_path_cache;
    module_file_path_cache[top_path.stem().string()] = top_path;
    std::optional<vector<path>> project_sources;
    auto projectSources = [&]() -> const vector<path> & {
        if (project_sources) return *project_sources;
        auto &sources = project_sources.emplace();
        const auto canonical_project = canonical(proj_dir);
        for (auto it = recursive_directory_iterator(canonical_project); it != recursive_directory_iterator(); ++it) {
            const auto &entry = *it;
            if (entry.is_directory()) {
                if (imports.directories.contains(entry.path())) it.disable_recursion_pending();
            } else if (entry.is_regular_file()) {
                sources.push_back(proj_dir / entry.path().lexically_relative(canonical_project));
            }
        }
        return sources;
    };
    if (!imports.candidates.empty()) {
        auto rejectCollision = [&](const path &source) {
            const auto match = imports.candidates.find(source.stem().string());
            if (match != imports.candidates.end())
                throw VulException("Component module " + match->first + " conflicts with project module: " +
                    source.string() + " and " + match->second.front().string());
        };
        imports.validateTop(top_path);
        rejectCollision(top_path);
        for (const auto &source : projectSources())
            if (source.extension() == vulsource::ModuleExtension) rejectCollision(source);
    }

    auto find_module_file = [&](const ModuleName& mod_name) -> std::optional<path> {
        auto iter = module_file_path_cache.find(mod_name);
        if (iter != module_file_path_cache.end()) {
            return iter->second;
        }
        const string candidate = mod_name + string(vulsource::ModuleExtension);
        {
            // find in project directory recursively
            vector<path> found_paths;
            for (const auto &source : projectSources()) {
                if (source.filename() == candidate) {
                    found_paths.push_back(source);
                }
            }
            if (found_paths.size() > 1) {
                string err_str = "Error: Multiple files found for module " + mod_name + ":";
                for (const auto& p : found_paths) {
                    err_str += "\n  " + p.string();
                }
                throw VulException(err_str);
            } else if (!found_paths.empty()) {
                module_file_path_cache[mod_name] = found_paths.front();
                return found_paths.front();
            }
        }
        // Legacy files are diagnostic hints only, never module inputs.
        for (const auto &source : projectSources()) {
            if (source.stem() == mod_name &&
                (vulsource::isLegacyHeader(source) || vulsource::hasExtension(source, ".cpp"))) {
                vulsource::requireExtension(source, vulsource::ModuleExtension, "Module");
            }
        }
        return std::nullopt;
    };

    // Headers can refer to types and constants exported by a child package.
    // Follow the active project declarations before evaluating any headers;
    // private component hierarchies stay within their own selected package.
    if (!imports.candidates.empty()) {
        std::deque<path> pending{top_path};
        unordered_set<ModuleName> visited{top_path.stem().string()};
        while (!pending.empty()) {
            auto source = pending.front();
            pending.pop_front();
            for (const auto &name : scanChildModuleNames(source.string())) {
                if (!visited.insert(name).second) continue;
                if (imports.candidates.contains(name)) {
                    project.components.emplace(name, imports.load(name, project.component_extractions));
                } else if (auto child = find_module_file(name)) {
                    pending.push_back(*child);
                }
            }
        }
    }
    for (const auto &[name, package] : project.components) {
        VulErrorContextGuard guard{"importing header of component " + package->origin.string()};
        auto header = parseTempModule(name, (package->root / "header.uh").string(), &project.global_names, true);
        VulStaticProject header_scope;
        importGlobalHeaderModule(header_scope, header);
        project.global_configlib.insert(header_scope.global_configlib.begin(), header_scope.global_configlib.end());
        for (const auto &bundle : header_scope.global_bundlelib) project.global_bundlelib.push_back(bundle);
        project.global_helper_codes.insert(project.global_helper_codes.end(),
            header_scope.global_helper_codes.begin(), header_scope.global_helper_codes.end());
        project.global_helper_debug.insert(project.global_helper_debug.end(),
            header_scope.global_helper_debug.begin(), header_scope.global_helper_debug.end());
    }

    parseProjectHeaders(project, header_files);
    if (!main_file_path.empty()) {
        VulErrorContextGuard _err{"reading test harness module from " + main_path.string()};
        project.test_harness = parseTestModule(main_path.string(), project.global_configlib, project.global_bundlelib);
    }

    struct InstanceToProcess {
        shared_ptr<VulStaticModuleInstance> ptr;
        VulStaticConfigLib config_overrides;
    };
    std::deque<InstanceToProcess> todo_queue;

    shared_ptr<VulStaticModuleInstance> top_instance = std::make_shared<VulStaticModuleInstance>();
    top_instance->module_name = top_path.stem().string();
    if (is_sim) {
        top_instance->instance_path = {"sim", "top"};
    } else {
        top_instance->instance_path = {"top"};
    }
    top_instance->filepath = top_path.string();
    todo_queue.push_back({top_instance, project.test_harness.top_config_overrides});

    uint32_t instance_count = 0;
    VulTempModuleCache temp_module_cache;
    struct ComponentModules {
        shared_ptr<const vulcomponent::Selection> selection;
        unordered_map<ModuleName, path> sources;
        VulTempModuleCache parsed;
    };
    VulTempModuleCache interfaces;
    using Implementation = vulcomponent::Implementation;
    unordered_map<const Implementation *, ComponentModules> component_modules;
    std::map<string, std::set<const Implementation *>> used;
    const bool simulation = component_backend == VulComponentBackend::Simulation;
    for (const auto &[name, package] : project.components) {
        VulErrorContextGuard guard{"parsing interface of component " + package->origin.string()};
        const auto interface_file = package->root / "interface.vul";
        auto &interface = interfaces[name];
        interface = parseTempModule(name, interface_file.string(), &project.global_names, false, true);
        std::unordered_set<string> parameters;
        for (const auto &param : interface.params) parameters.insert(param.name);
        for (const auto *backend : {&package->simulation, &package->rtl}) {
            for (const auto &impl : *backend) {
                for (const auto &condition : impl.when) {
                    if (!parameters.contains(condition.parameter))
                        throw VulException("Unknown component PARAMETER " + condition.parameter +
                            " in condition for " + impl.source.string());
                }
            }
        }
    }

    while (!todo_queue.empty()) {
        auto [instance_ptr, config_overrides] = todo_queue.front();
        todo_queue.pop_front();

        VulErrorContextGuard _err{"parsing instance " + instance_ptr->concatInstancePath("::", true) + " of module " + instance_ptr->module_name};
        const ModuleName& mod_name = instance_ptr->module_name;
        const VulTempModule *temp_mod_ptr = nullptr;
        if (instance_ptr->parent && instance_ptr->parent->component) {
            instance_ptr->component = instance_ptr->parent->component;
        } else if (auto component = project.components.find(mod_name); component != project.components.end()) {
            const auto &package = component->second;
            const auto &interface = interfaces.at(mod_name);
            auto scope = project.global_configlib;
            auto parameters = resolveModuleParameters(interface, config_overrides, scope);
            for (const auto &[name, value] : config_overrides)
                if (!parameters.contains(name)) throw VulException("Unknown child PARAMETER: " + name);
            const auto &impl = package->select(simulation, parameters, instance_ptr->concatInstancePath("::"));
            config_overrides = std::move(parameters);
            auto &selection = component_modules[&impl].selection;
            if (!selection) {
                selection = std::make_shared<vulcomponent::Selection>(package, impl);
                used[mod_name].insert(&impl);
            }
            instance_ptr->component = selection;
            if (!simulation) temp_mod_ptr = &interface;
        }

        if (simulation && instance_ptr->component) {
            const auto &selection = instance_ptr->component;
            const auto &package = selection->package;
            const auto &impl = selection->implementation;
            VulErrorContextGuard guard{"loading simulation module from component " + package->origin.string()};
            for (auto parent = instance_ptr->parent; parent && parent->component == selection; parent = parent->parent)
                if (parent->module_name == mod_name)
                    throw VulException("Recursive component simulation instantiation of " + mod_name);

            auto &modules = component_modules.at(&impl);
            if (modules.sources.empty()) {
                modules.sources.emplace(package->module, package->root / impl.source);
                for (const auto &file : impl.private_modules) {
                    const auto [previous, inserted] = modules.sources.emplace(file.stem().string(), package->root / file);
                    if (!inserted)
                        throw VulException("Duplicate component simulation module: " + previous->second.string() +
                            " and " + file.string());
                }
            }
            const auto source = modules.sources.find(mod_name);
            if (source == modules.sources.end())
                throw VulException("Component simulation module not found in package: " + mod_name);
            auto parsed = modules.parsed.find(mod_name);
            if (parsed == modules.parsed.end()) {
                const auto interface_path = mod_name == package->module ? (package->root / "interface.vul").string() : "";
                parsed = modules.parsed.emplace(mod_name,
                    parseTempModule(mod_name, source->second.string(), &project.global_names,
                        false, false, interface_path, selection.get())).first;
            }
            temp_mod_ptr = &parsed->second;
        } else if (!temp_mod_ptr) {
            auto parsed = temp_module_cache.find(mod_name);
            if (parsed == temp_module_cache.end()) {
                auto source = find_module_file(mod_name);
                if (!source) throw VulException("Module file not found for module: " + mod_name);
                parsed = temp_module_cache.emplace(mod_name,
                    parseTempModule(mod_name, source->string(), &project.global_names)).first;
            }
            temp_mod_ptr = &parsed->second;
        }
        instantiateModule(
            *instance_ptr,
            *temp_mod_ptr,
            config_overrides,
            project.global_configlib,
            project.global_bundlelib
        );
        for (const auto &[name, value] : config_overrides) {
            if (!instance_ptr->local_parameters.contains(name))
                throw VulException("Unknown child PARAMETER: " + name);
        }
        if (simulation && instance_ptr->component) {
            const auto &model = *instance_ptr->component;
            for (auto &rom : instance_ptr->roms) {
                if (!model.implementation.auto_discover)
                    rom.init_path = model.resolveSimulationFile(instance_ptr->filepath, rom.init_path).generic_string();
                model.package->simulationResourcePath(rom.init_path);
            }
        }

        instance_ptr->instance_id = instance_count++;

        // Expand physical instances; their declaration paths still identify shared generated definitions.
        for (const auto& [child_name, decl] : instance_ptr->instances) {
            if (decl.array_dims.size() > 2) throw VulException("Only up to 2 child instance array dimensions are currently supported");
            vector<ConfigRealValue> coords;
            std::function<void(size_t)> expand = [&](size_t dim) {
                if (dim < decl.array_dims.size()) {
                    for (ConfigRealValue i = 0; i < decl.array_dims[dim]; ++i) {
                        coords.push_back(i); expand(dim + 1); coords.pop_back();
                    }
                    return;
                }
                auto child = std::make_shared<VulStaticModuleInstance>();
                child->instance_path = instance_ptr->instance_path;
                child->instance_path.push_back(concreteInstanceName(child_name, coords));
                child->instance_decl_name = child_name;
                child->clock_div = decl.clock_div;
                child->clock_phase = decl.clock_phase;
                child->clock_domain = decl.clock_domain;
                child->instance_array_indices = coords;
                child->module_name = decl.module_name;
                child->parent = instance_ptr;
                auto overrides = decl.parameter_overrides;
                for (const auto &[axis, name] : decl.coordinate_bindings) {
                    overrides[name] = coords.at(axis);
                }
                instance_ptr->children.push_back(child);
                todo_queue.push_back({child, overrides});
            };
            expand(0);
        }
    }
    for (const auto &[name, implementations] : used)
        project.used_components.emplace(name, project.components.at(name)->selectedFiles(implementations));
    project.top_module_instance = top_instance;

    materializeConcreteConnections(project.top_module_instance);
    bindAsyncQueues(*project.top_module_instance);
    planClocks(*project.top_module_instance);
    validateStaticProject(project);

    printf("Successfully parsed project. Summary:\n");
    size_t component_count = 0;
    for (const auto &[impl, modules] : component_modules) component_count += simulation ? modules.parsed.size() : 1;
    printf("Parse %zu modules:\n", module_file_path_cache.size() + component_count);
    for (const auto& [mod_name, mod_path] : module_file_path_cache) {
        printf("  [%s]: %s\n", mod_name.c_str(), mod_path.string().c_str());
    }
    for (const auto &[impl, modules] : component_modules) {
        const auto &package = modules.selection->package;
        printf("  [%s]: component %s (%s)\n", package->module.c_str(), package->origin.string().c_str(), impl->source.string().c_str());
        for (const auto &[module, parsed] : modules.parsed)
            if (module != package->module)
                printf("  [%s::%s]: %s\n", package->module.c_str(), module.c_str(), parsed.filepath.c_str());
    }
    printf("Instance hierarchy:\n");
    vector<pair<shared_ptr<VulStaticModuleInstance>, size_t>> dfs_stack;
    dfs_stack.reserve(64);
    dfs_stack.push_back({top_instance, 1});
    while (!dfs_stack.empty()) {
        auto [node, depth] = dfs_stack.back();
        dfs_stack.pop_back();

        for (size_t i = 0; i < depth; ++i) {
            putchar(' ');
        }
        const std::string instance_path_str = node->concatInstancePath("::", true);
        printf("%s [%s]\n", instance_path_str.c_str(), node->module_name.c_str());

        for (size_t i = node->children.size(); i > 0; --i) {
            dfs_stack.push_back({node->children[i - 1], depth + 1});
        }
    }
    printf("Total instances: %d\n", instance_count);

    if (!is_sim) {
        printf("No main file provided, skipping simulation setup.\n");
        return project;
    }

    printf("Setting up simulation hierarchy and update sequence...\n");

    shared_ptr<VulStaticModuleInstance> fake_main = std::make_shared<VulStaticModuleInstance>();
    fake_main->instance_path = {"sim", "main"};
    fake_main->module_name = "TestMain";
    fake_main->instance_id = instance_count + 1;
    fake_main->tick_blocks.push_back(VulTickBlock());

    shared_ptr<VulStaticModuleInstance> sim_top = std::make_shared<VulStaticModuleInstance>();
    sim_top->instance_path = {"sim"};
    sim_top->module_name = "SimTop";
    sim_top->filepath = main_file_path;
    sim_top->instance_id = instance_count + 2;
    sim_top->tick_blocks.push_back(VulTickBlock());

    for (const auto &req_entry: project.top_module_instance->requests) {
        fake_main->services[req_entry.first] = req_entry.second;
        VulLogicBlock logic_block;
        logic_block.block_id = fake_main->services.size();
        logic_block.with_priority = false;
        fake_main->serv_logic_blocks[req_entry.first] = logic_block;
        VulReqServConnection conn;
        conn.req_instance = "top";
        conn.req_name = req_entry.first;
        conn.serv_instance = "main";
        conn.serv_name = req_entry.first;
        sim_top->req_connections.push_back(conn);
    }
    for (const auto &serv_entry: project.top_module_instance->services) {
        // CR-S services already have a hardware caller inside the top module.
        // Do not invent a second TestMain caller for these internal transactions.
        if (project.top_module_instance->child_driven_ports.contains(serv_entry.first)) continue;
        fake_main->requests[serv_entry.first] = serv_entry.second;
        fake_main->tick_blocks[0].external_requests.push_back(serv_entry.first);
        VulReqServConnection conn;
        conn.req_instance = "main";
        conn.req_name = serv_entry.first;
        conn.serv_instance = "top";
        conn.serv_name = serv_entry.first;
        sim_top->req_connections.push_back(conn);
    }

    VulStaticInstanceDecl main_decl;
    main_decl.name = "main";
    main_decl.module_name = "TestMain";
    sim_top->instances["main"] = main_decl;
    VulStaticInstanceDecl top_decl;
    top_decl.name = "top";
    top_decl.module_name = project.top_module_instance->module_name;
    sim_top->instances["top"] = top_decl;

    sim_top->children.push_back(fake_main);
    sim_top->children.push_back(project.top_module_instance);

    fake_main->parent = sim_top;
    project.top_module_instance->parent = sim_top;

    // The project subtree was expanded before validation. Only the harness is new.
    materializeLocalConnections(*sim_top);
    auto &callbacks = project.test_harness.callback_order;
    for (const auto &name : project.test_harness.service_order) {
        auto it = fake_main->services.find(name);
        if (it == fake_main->services.end()) continue; // Diagnosed during harness binding.
        for (uint32_t idx = 0; idx < it->second.array_size; ++idx) callbacks.push_back({{name, idx}});
    }
    setupUpdateSequence(sim_top, callbacks);

    printf("Setup complete.\n");

    return project;
}
