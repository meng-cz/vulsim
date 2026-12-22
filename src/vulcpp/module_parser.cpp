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

#include "module_parser.hpp"
#include "component/package.hpp"

#include "common.hpp"
#include "context.hpp"
#include "declaration_args.hpp"
#include "module_handlers.hpp"
#include "versioning.hpp"
#include "types/specialize.hpp"
#include "source_files.hpp"
#include "../cppparse.hpp"

#include <algorithm>
#include <regex>

using namespace cppparse;

// PROJECT is file metadata, independent of INTERFACE and VERSION selection.
static string takeProjectPath(vector<MacroEntry> &entries, const VCPPModuleContext &context) {
    string result;
    bool seen = false;
    for (const auto &entry : entries) {
        if (entry.name != "PROJECT") continue;
        VulErrorContextGuard guard{"PROJECT at " + context.getOriginalPosition(entry.pos)};
        if (context.is_global_header) throw VulException("PROJECT is only allowed in module implementation files");
        if (seen) throw VulException("Multiple PROJECT declarations are not allowed");
        seen = true;
        if (entry.has_body) throw VulException("PROJECT must be a declaration without code block");
        result = parsePathMacroArg(entry.args.at(0));
        if (result.empty()) throw VulException("PROJECT path cannot be empty");
    }
    std::erase_if(entries, [](const auto &entry) { return entry.name == "PROJECT"; });
    return result;
}

string scanModuleProjectPath(const string &filepath) {
    vulsource::requireExtension(filepath, vulsource::ModuleExtension, "Module");
    VulErrorContextGuard guard{"scanning PROJECT in module file " + filepath};
    auto stripped = stripComments(readFileLines(filepath));
    VCPPModuleContext context;
    context.temp.filepath = filepath;
    context.line_mapping = std::move(stripped.mapping);
    auto entries = findAllMacroEntries(stripped.lines);
    // Only normalize metadata: global symbols are not available yet.
    for (auto &entry : entries) {
        if (entry.name == "PROJECT") entry = normalizeDeclaration(entry, context.getOriginalPosition(entry.pos));
    }
    return takeProjectPath(entries, context);
}

static void collectSimulationHeaders(
    VCPPModuleContext &context, const vector<string> &lines, const vulcomponent::Selection &selection
) {
    static const std::regex directive(R"(^\s*#\s*([a-zA-Z_]+)\b)");
    static const std::regex quoted_header(R"inc(^\s*#\s*include\s*"([^"]+\.hpp)"\s*$)inc");
    unordered_set<string> seen;
    size_t conditional_depth = 0;
    for (size_t i = 0; i < lines.size(); ++i) {
        const auto &line = lines[i];
        std::smatch match;
        if (!std::regex_search(line, match, directive)) continue;
        const string name = match[1];
        if (name == "if" || name == "ifdef" || name == "ifndef") {
            ++conditional_depth;
        } else if (name == "endif" && conditional_depth > 0) {
            --conditional_depth;
        } else if (name == "include" && std::regex_match(line, match, quoted_header)) {
            VulErrorContextGuard guard{"resolving component #include at " +
                context.getOriginalPosition({static_cast<int32_t>(i), 0})};
            if (conditional_depth != 0)
                throw VulException("Component C++ header includes in .vul must be unconditional");
            auto file = selection.resolveSimulationFile(context.temp.filepath, match[1].str());
            auto output_header = (selection.package->outputPath() / file).generic_string();
            if (seen.insert(output_header).second)
                context.temp.simulation_headers.push_back(std::move(output_header));
        }
    }
}

static vector<MacroEntry> readModuleEntries(VCPPModuleContext &context, const string &path,
                                            const vulcomponent::Selection *simulation_model = nullptr,
                                            bool preview = false) {
    context.temp.filepath = path;
    auto stripped = stripComments(readFileLines(path));
    context.line_mapping = std::move(stripped.mapping);
    if (simulation_model) collectSimulationHeaders(context, stripped.lines, *simulation_model);
    auto entries = preview ? findPublicMacroEntries(stripped.lines) : findAllMacroEntries(stripped.lines);
    for (auto &entry : entries) {
        VulErrorContextGuard guard{"Declaration at " + context.getOriginalPosition(entry.pos)};
        if (entry.name == "REQUEST_CALLER")
            throw VulException("REQUEST_CALLER has been retired; REQUEST calls are analyzed from the VULC++ simulation implementation");
        entry = normalizeDeclaration(entry, context.getOriginalPosition(entry.pos));
    }
    return entries;
}

vector<VulParameterSchema> scanParameterSchema(const string &filepath, bool *has_interface) {
    VulErrorContextGuard guard{"scanning parameter schema in " + filepath};
    VCPPModuleContext context;
    auto entries = readModuleEntries(context, filepath, nullptr, true);
    takeProjectPath(entries, context);
    const bool embedded = !entries.empty() && entries.front().name == "INTERFACE";
    if (has_interface) *has_interface = embedded;
    if (embedded) entries = parseNestedMacroEntriesPreservingPositions(entries.front(), context);
    return vulgeneric::parameterSchema(entries);
}

vector<string> scanChildModuleNames(const string &filepath) {
    VulErrorContextGuard guard{"scanning child modules in " + filepath};
    VCPPModuleContext context;
    auto entries = readModuleEntries(context, filepath);
    takeProjectPath(entries, context);
    // This is a dependency scan, not a second interface validator. Only
    // unconditional dependencies are available until arguments are bound.
    auto selected = std::find_if(entries.begin(), entries.end(), [](const auto &e) {
        return e.name == "USE_VERSION";
    });
    if (selected != entries.end()) {
        for (const auto &entry : entries) {
            if (entry.name == "VERSION" && entry.args == selected->args) {
                entries = parseNestedMacroEntriesPreservingPositions(entry, context);
                break;
            }
        }
    }
    map<string, string> aliases;
    for (const auto &entry : entries)
        if (entry.name == "MODULE_ALIAS") aliases.emplace(entry.args.at(0), entry.args.at(1));

    vector<string> names;
    for (const auto &entry : entries) {
        if (entry.name != "CHILD_INSTANCE") continue;
        string name = entry.args.at(0);
        std::set<string> seen;
        while (aliases.contains(name) && seen.insert(name).second) name = aliases.at(name);
        names.push_back(name);
    }
    return names;
}

VulTempModule parseTempModule(
    const string &module_name,
    const string &module_filepath,
    unordered_map<string, string> *global_names,
    bool is_global_header,
    bool is_component_interface,
    const string &external_interface_path,
    const vulcomponent::Selection *simulation_model,
    const VulBindingContext *binding
) {
    vulsource::requireExtension(module_filepath,
        is_global_header ? vulsource::HeaderExtension : vulsource::ModuleExtension,
        is_global_header ? "Global header" : "Module");
    VulErrorContextGuard _err{"Parsing module '" + module_name + "' from file '" + module_filepath + "'"};

    VCPPModuleContext context;
    context.binding = binding;
    context.temp.name = module_name;
    context.temp.filepath = module_filepath;
    context.global_names = global_names;
    context.is_global_header = is_global_header;

    auto readInterface = [&](vector<MacroEntry> entries) {
        if (binding) vulgeneric::specialize(entries, context, vulgeneric::Scope::Interface);
        auto interface = validateInterfaceEntries(std::move(entries), context);
        for (const auto &entry : interface.entries)
            VCPPModuleHandlerRegistry::instance().run(context, entry);
        interface.entries.clear();
        return interface;
    };

    std::optional<InterfaceEntries> interface;
    if (!external_interface_path.empty()) {
        VulErrorContextGuard guard{"parsing component interface " + external_interface_path};
        interface = readInterface(readModuleEntries(context, external_interface_path));
    }

    auto entries = readModuleEntries(context, module_filepath,
        is_component_interface ? nullptr : simulation_model, is_component_interface);
    takeProjectPath(entries, context);
    if (interface) {
        if (std::any_of(entries.begin(), entries.end(), [](const auto &e) { return e.name == "INTERFACE"; }))
            throw VulException("E_INTERFACE: Component simulation must declare its interface only in interface.vul");
        MacroEntry marker{};
        marker.name = "INTERFACE";
        entries.insert(entries.begin(), std::move(marker));
    } else if (binding && !entries.empty() && entries.front().name == "INTERFACE") {
        if (!entries.front().has_body) throw VulException("INTERFACE must use a code block");
        interface = readInterface(parseNestedMacroEntriesPreservingPositions(entries.front(), context));
    }

    if (is_component_interface && !interface && !(binding && binding->legacy_module)) {
        interface = readInterface(std::move(entries));
    }
    if (is_component_interface && interface) {
        context.temp.interface_only = true;
    } else {
        if (!is_global_header) {
            if (binding && !interface) vulgeneric::specialize(entries, context, vulgeneric::Scope::Module);
            entries = selectVersionedModuleEntries(entries, context, interface ? &*interface : nullptr);
            if (is_component_interface) {
                // A legacy module has no separate declaration block. Retain
                // the interface signature of an inline SERVICE or QUERY.
                context.temp.interface_only = true;
                std::erase_if(entries, [](const MacroEntry &e) {
                    return e.name != "SERVICE" && e.name != "QUERY" && e.name != "REQUEST" &&
                           e.name != "ASYNCENQ" && e.name != "ASYNCDEQ";
                });
            }
        }
        for (const auto &entry : entries)
            VCPPModuleHandlerRegistry::instance().run(context, entry);
    }
    if (binding) vulgeneric::canonicalizePorts(context.temp, binding->global_bundles);
    return std::move(context.temp);
}
