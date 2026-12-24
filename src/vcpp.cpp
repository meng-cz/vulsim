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

#include "vcpp.hpp"

#include "vulcpp/project_parser.hpp"
#include "vulir/project.hpp"
#include "vulcpp/reader.hpp"

vulir::Design vulcpp::readPackage(const string &name, const std::filesystem::path &path,
                                  vulir::FileRole role, const vulcomponent::Selection *model) {
    vulir::Design design;
    const auto &unit = readUnit(design, name, path, role, model != nullptr);
    if (model) {
        auto &headers = design.environment.simulation_headers.at(unit.id);
        for (auto &header : headers) {
            const auto file = model->resolveSimulationFile(path, header);
            header = (model->package->outputPath() / file).generic_string();
        }
    }
    return design;
}

void parseProjectHeaders(VulStaticProject &project, const vector<std::filesystem::path> &headers,
                         const vector<string> &extra_headers) {
    vulir::Project declarations;
    vulcpp::readHeaders(declarations, headers, extra_headers);
    vulir::bindHeaders(project, declarations.design());
}

VulStaticProject parseVcppStaticProject(
    const string &project_dir,
    const string &top_file_path,
    const string &main_file_path,
    const vulcomponent::Imports &imports,
    VulComponentBackend component_backend,
    const string &library,
    std::ostream *explain, std::ostream *events
) {
    vulcpp::Search search{imports.candidates, imports.directories, imports.options.cache, imports.headers};
    if (!imports.candidates.empty())
        search.validate_top = [&](const auto &path) { imports.validateTop(path); };
    for (const auto &[slot, kind] : imports.slots) search.imports.push_back({kind, slot});
    auto project = vulcpp::readProject(project_dir, top_file_path, main_file_path, std::move(search));
    vulir::BuildOptions options;
    options.imports = imports;
    options.backend = component_backend;
    options.library = library;
    options.explain = explain;
    options.events = events;
    options.release = imports.target.release;
    options.circt = imports.target.route == "circt";
    options.packages = vulcpp::readPackage;
    auto result = project.analyze(options);
    if (!result.ok()) vulir::raiseDiagnostic(result.status);
    return std::move(result.project);
}
