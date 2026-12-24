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
#include "cppparse.hpp"
#include "common.hpp"
#include "declaration_args.hpp"
#include "source_files.hpp"

using namespace cppparse;

string scanModuleProjectPath(const string &filepath) {
    vulsource::requireExtension(filepath, vulsource::ModuleExtension, "Module");
    VulErrorContextGuard guard{"scanning PROJECT in module file " + filepath};
    auto stripped = stripComments(readFileLines(filepath));
    string result;
    for (auto &raw : findAllMacroEntries(stripped.lines)) {
        if (raw.name != "PROJECT") continue;
        if (!result.empty()) throw VulException("Multiple PROJECT declarations are not allowed");
        const auto entry = normalizeDeclaration(raw, filepath + " Line " + std::to_string(stripped.mapping.at(raw.pos.line) + 1));
        if (entry.has_body) throw VulException("PROJECT must be a declaration without code block");
        result = parsePathMacroArg(entry.args.at(0));
        if (result.empty()) throw VulException("PROJECT path cannot be empty");
    }
    return result;
}
