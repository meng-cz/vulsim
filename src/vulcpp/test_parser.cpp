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

#include "test_parser.hpp"
#include "module/instance.hpp"
#include "types/layout.hpp"
#include "types/specialize.hpp"

#include "common.hpp"
#include "declaration_args.hpp"
#include "test_handlers.hpp"
#include "source_files.hpp"
#include "../cppparse.hpp"
#include "../stringop.hpp"
#include "../vullib.hpp"

using namespace cppparse;
using namespace stringop;

// Actual arguments in Main share the expression, type and cycle checks
// used by CHILD_INSTANCE. Keep this scope separate from the DUT so
// defaults from the DUT cannot affect the caller's expressions.
static void bindTopArguments(VCPPTestContext &context, vector<MacroEntry> &parameters,
                             const std::set<string> &global_booleans, bool trace_bindings) {
    if (parameters.empty()) return;
    VCPPModuleContext caller;
    caller.temp.filepath = context.filepath;
    caller.line_mapping = context.line_mapping;
    VulArguments empty;
    VulBindingContext binding{context.config_lib, context.bundle_lib, empty};
    binding.global_booleans = &global_booleans;
    binding.trace = trace_bindings;
    caller.binding = &binding;
    vulgeneric::specialize(parameters, caller, vulgeneric::Scope::Test);
    auto &bindings = caller.temp.bindings;
    context.test.top_arguments = {std::move(bindings.parameters), std::move(bindings.types),
                                  std::move(bindings.options), std::move(bindings.booleans), std::move(bindings.trace)};
}

VulStaticTestHarnessModule parseTestModule(
    const string &test_filepath,
    const VulStaticConfigLib &config_lib,
    const VulStaticBundleLib &bundle_lib,
    const std::set<string> &global_booleans,
    bool trace_bindings
) {
    vulsource::requireExtension(test_filepath, vulsource::TestExtension, "Test Main");
    VCPPTestContext context;
    context.config_lib = config_lib;
    context.bundle_lib = bundle_lib;
    context.filepath = test_filepath;

    VulErrorContextGuard _err{"Parsing test module from file '" + test_filepath + "'"};

    vector<string> code_lines = readFileLines(test_filepath);
    auto trim_res = stripComments(code_lines);
    context.line_mapping = std::move(trim_res.mapping);
    code_lines = std::move(trim_res.lines);

    const string prefix = "#include";
    for (const auto &line_raw : code_lines) {
        string line = trim(line_raw);
        if (line.rfind(prefix, 0) != 0) {
            continue;
        }
        size_t first_quote = line.find_first_of("\"<", prefix.size());
        if (first_quote == string::npos) {
            continue;
        }
        const bool angled = line[first_quote] == '<';
        size_t second_quote = line.find(angled ? '>' : '"', first_quote + 1);
        if (second_quote == string::npos || second_quote <= first_quote + 1) {
            continue;
        }
        string included_path = trim(line.substr(first_quote + 1, second_quote - first_quote - 1));
        if (vulsource::isVulInclude(included_path)) {
            continue;
        }
        // Quoted C++ headers retain the existing behavior (not propagated).
        if (!angled) {
            continue;
        }
        bool escaped = false;
        // Also recognize the original unqualified runtime header names in Main files.
        for (auto s : VulLibFiles) {
            if (included_path == s || included_path == std::filesystem::path(s).filename()) {
                escaped = true;
                break;
            }
        }
        for (auto s : VulEscapedHeaders) {
            if (included_path == s) {
                escaped = true;
                break;
            }
        }
        if (escaped) {
            continue;
        }
        context.test.includedHeaders.push_back(included_path);
    }

    vector<MacroEntry> macro_entries = findAllMacroEntries(code_lines);
    vector<MacroEntry> parameters;
    std::set<string> seen;
    for (auto &entry : macro_entries) {
        VulErrorContextGuard declaration_context{"Declaration at " + context.getOriginalPosition(entry.pos)};
        // A two-argument Main override only selects a name. The module
        // declaration is authoritative for the allowed set of options.
        if (entry.name == "OPTION_PARAMETER" && entry.args.size() == 2)
            entry.args.push_back(entry.args[1]);
        auto normalized = normalizeDeclaration(entry, context.getOriginalPosition(entry.pos));
        if (entry.name == "PARAMETER" || entry.name == "BOOL_PARAMETER" ||
            entry.name == "TYPE_PARAMETER" || entry.name == "OPTION_PARAMETER") {
            if (entry.has_body || normalized.args.size() < 2)
                throw VulException("E_ARG: " + entry.name + " requires a name and value");
            if (!seen.insert(normalized.args[0]).second)
                throw VulException("E_ARG: duplicate top argument: " + normalized.args[0]);
            parameters.push_back(std::move(normalized));
        } else {
            VCPPTestHandlerRegistry::instance().run(context, normalized);
        }
    }
    bindTopArguments(context, parameters, global_booleans,trace_bindings);
    return std::move(context.test);
}

// Main's actual arguments are needed to elaborate Top. The test ports can
// refer back to Top's public exports only after that elaboration is complete.
void bindTestPortTypes(VulStaticTestHarnessModule &test, const VulStaticModuleInstance &top,
                       const VulStaticBundleLib &bundles, const VulStaticConfigLib &config) {
    auto resolve = [&](VulStaticTypeSignature type) {
        const auto &name = type.type;
        if (name.starts_with("TYPEOF(") && name.ends_with(')')) {
            const auto args = splitTopLevelCsv(name.substr(7,name.size() - 8));
            if (args.size() != 2 || args.front() != "top" || !top.bindings.exported_types.contains(args[1]))
                throw VulException("E_BIND: " + name + " in a test signature requires TYPEOF(top, public_type)");
            type = parseTypeSignature(top.bindings.exported_types.at(args[1]), config);
        }
        return vulgeneric::canonicalType(type, bundles);
    };
    auto canonicalize = [&](auto &ports) {
        for (auto &[_, port] : ports) {
            for (auto *fields : {&port.args, &port.rets})
                for (auto &[type, name] : *fields)
                    type = resolve({type, 0}).toString();
        }
    };
    canonicalize(test.requests);
    canonicalize(test.services);
    for (auto &[_, query] : test.queries) query.ret_type = resolve(query.ret_type);
}

std::pair<string, string> scanTestModuleBindingPaths(const string &test_filepath) {
    vulsource::requireExtension(test_filepath, vulsource::TestExtension, "Test Main");
    vector<string> code_lines = readFileLines(test_filepath);
    auto stripped = stripComments(code_lines);
    VCPPTestContext context;
    context.filepath = test_filepath;
    context.line_mapping = stripped.mapping;
    code_lines = std::move(stripped.lines);
    vector<MacroEntry> macro_entries = findAllMacroEntries(code_lines);

    string top_module_path;
    string project_dir_path;
    for (const auto &raw_entry : macro_entries) {
        if (raw_entry.name != "TOP" && raw_entry.name != "PROJECT") continue;
        const auto entry = normalizeDeclaration(raw_entry, test_filepath + ":" + context.getOriginalPosition(raw_entry.pos));
        if (entry.name == "TOP") {
            if (entry.args.size() != 1) {
                throw VulException("TOP requires exactly 1 argument");
            }
            if (!top_module_path.empty()) {
                throw VulException("Multiple TOP declarations are not allowed");
            }
            top_module_path = parsePathMacroArg(entry.args[0]);
        } else if (entry.name == "PROJECT") {
            if (entry.args.size() != 1) {
                throw VulException("PROJECT requires exactly 1 argument");
            }
            if (!project_dir_path.empty()) {
                throw VulException("Multiple PROJECT declarations are not allowed");
            }
            project_dir_path = parsePathMacroArg(entry.args[0]);
        }
    }
    return {top_module_path, project_dir_path};
}
