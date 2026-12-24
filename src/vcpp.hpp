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

#pragma once

#include "project.h"
#include "module/instance.hpp"

VulStaticProject parseVcppStaticProject(
    const string &dirpath,
    const string &top_file,
    const string &main_file,
    const vulcomponent::Imports &imports = {},
    VulComponentBackend component_backend = VulComponentBackend::Simulation,
    const string &library = {},
    std::ostream *explain = nullptr, std::ostream *events = nullptr
);

void parseProjectHeaders(VulStaticProject &project, const vector<std::filesystem::path> &headers,
                         const vector<string> &extra_headers);

namespace vulcpp {
vulir::Design readPackage(const std::string &name, const std::filesystem::path &,
                          vulir::FileRole, const vulcomponent::Selection *model = nullptr);
} // namespace vulcpp
