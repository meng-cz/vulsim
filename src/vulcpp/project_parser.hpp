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

#include "../project.h"

struct VulTempModule;

void importGlobalHeaderModule(VulStaticProject &project, const VulTempModule &header_module);
void parseProjectHeaders(VulStaticProject &project, const vector<std::filesystem::path> &header_files,
                         const vector<string> &extra_headers);

VulStaticProject parseVcppStaticProjectImpl(
    const string &project_dir,
    const string &top_file_path,
    const string &main_file_path,
    const vulcomponent::Imports &imports,
    VulComponentBackend component_backend,
    const string &library = {},
    std::ostream *explain = nullptr
);
