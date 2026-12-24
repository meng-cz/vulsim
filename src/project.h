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

#include "module/harness.hpp"
#include "configlib.h"
#include "bundlelib.h"
#include "component/package.hpp"

#include <unordered_map>
#include <set>

struct VulStaticModuleInstance;
struct VulResource;

enum class VulComponentBackend { Simulation, RTL };

struct VulStaticProject {
    std::map<string, std::shared_ptr<const VulResource>> resources;
    string                     project_dir_path; // Resolved directory for modules and resources.
    VulStaticConfigLib          global_configlib;
    std::set<string>            global_booleans;
    VulStaticBundleLib          global_bundlelib;
    vector<string>              global_helper_codes;
    VulDebugLocs                global_helper_debug;
    std::unordered_map<string, string> global_names;

    vulcomponent::Extractions   component_extractions;
    vulcomponent::Index         components;
    std::map<string, vulcomponent::Files> used_components;
    std::map<string,std::filesystem::path> component_debug_sources; // Temporary source -> stable output path.
    string component_report; // Written after output directory preparation.
    string component_lock; // Reproducible resolution and resource list for publication.

    VulStaticTestHarnessModule  test_harness;
    // Only a project with a test harness has a synthetic root. It owns both
    // TestMain and the DUT, whose parent links are weak.
    shared_ptr<VulStaticModuleInstance> sim_top;
    shared_ptr<VulStaticModuleInstance> top_module_instance;
};
