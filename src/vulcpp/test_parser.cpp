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
#include "common.hpp"
#include "declaration_args.hpp"
#include "source_files.hpp"

using namespace cppparse;

std::pair<string, string> scanTestModuleBindingPaths(const string &test_filepath) {
    vulsource::requireExtension(test_filepath, vulsource::TestExtension, "Test Main");
    vector<string> code_lines = readFileLines(test_filepath);
    auto stripped = stripComments(code_lines);
    code_lines = std::move(stripped.lines);
    vector<MacroEntry> macro_entries = findAllMacroEntries(code_lines);

    string top_module_path;
    string project_dir_path;
    for (const auto &raw_entry : macro_entries) {
        if (raw_entry.name != "TOP" && raw_entry.name != "PROJECT") continue;
        const auto entry = normalizeDeclaration(raw_entry, test_filepath + " Line " + std::to_string(stripped.mapping.at(raw_entry.pos.line) + 1));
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
