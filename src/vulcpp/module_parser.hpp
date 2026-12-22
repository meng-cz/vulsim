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

#include "module/declaration.hpp"

namespace vulcomponent { struct Selection; }

#include <unordered_map>

VulTempModule parseTempModule(
    const string &module_name,
    const string &module_filepath,
    unordered_map<string, string> *global_names = nullptr,
    bool is_global_header = false,
    bool is_component_interface = false,
    const string &external_interface_path = {},
    const vulcomponent::Selection *simulation_model = nullptr,
    const VulBindingContext *binding = nullptr
);

// Read file-level PROJECT before parsing global headers.
string scanModuleProjectPath(const string &filepath);

// Determine component dependencies before importing their global headers.
vector<string> scanChildModuleNames(const string &filepath);

vector<VulParameterSchema> scanParameterSchema(const string &filepath, bool *has_interface = nullptr);
