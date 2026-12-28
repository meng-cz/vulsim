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
#include "discovery.hpp"
#include "reader.hpp"
#include <iostream>

namespace vulcpp {
using std::string;
using std::vector;

static void install(Project &project, vulir::Design design) {
    auto result = project.execute(vulir::ReplaceDesign{std::move(design)});
    if (!result.ok()) vulir::raiseDiagnostic(std::move(result.status));
    project.clearHistory(); // loading establishes the initial undo baseline
}

void readHeaders(Project &project, const vector<std::filesystem::path> &headers,
                 const vector<string> &extra_headers) {
    auto design = project.design();
    detail::appendHeaders(design, headers, extra_headers);
    install(project, std::move(design));
}

Project readProject(const string &project_dir, const string &top_file_path,
                    const string &main_file_path, Search imports) {
    Project project;
    vulir::Design design;
    auto sources = detail::readEntry(design, project_dir, top_file_path, main_file_path,
                                     std::move(imports), &std::cerr);
    // Component conflicts apply to unused modules too. Discard this index so
    // subsequent builds keep seeing filesystem changes.
    if (!sources.imports.candidates.empty()) {
        sources.files();
        sources.index.reset();
    }
    install(project, std::move(design));

    project.setProvider([sources = std::move(sources)] {
        return [sources, children = std::map<string, vulir::Design>{}]
               (const string &name) mutable -> std::optional<vulir::UnitView> {
            auto it = children.find(name);
            if (it == children.end()) {
                auto path = sources.find(name);
                if (!path) return std::nullopt;
                // Use the throwing reader to keep the original diagnostic context.
                vulir::Design child;
                readUnit(child, name, *path, vulir::FileRole::Module);
                it = children.emplace(name, std::move(child)).first;
            }
            const auto &child = it->second;
            return vulir::UnitView{child.document.units.front(), child.environment, &child.document};
        };
    });
    return project;
}
} // namespace vulcpp
