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
#include "module/resources.hpp"
#include "configlib.h"
#include "bundlelib.h"
#include <map>
#include <set>
#include <memory>

struct VulStaticModuleInstance;
namespace vulir { struct EmissionInputs; }

// Concrete tree shared by analysis and emission. Neither project is a
// substitute for the other at a backend boundary.
struct VulConcreteProject {
    std::map<string, std::shared_ptr<const VulResource>> resources;
    VulStaticConfigLib          global_configlib;
    std::set<string> global_booleans;
    VulStaticBundleLib          global_bundlelib;
    vector<string>              global_helper_codes;
    VulDebugLocs                global_helper_debug;
    string component_lock;
    VulStaticTestHarnessModule  test_harness;
    // Only a project with a test harness has a synthetic root. It owns both
    // TestMain and the DUT, whose parent links are weak.
    shared_ptr<VulStaticModuleInstance> sim_top;
    shared_ptr<VulStaticModuleInstance> top_module_instance;
};

// Single-use projection of the static model, including all captured inputs.
struct VulEmissionProject : VulConcreteProject {
    std::map<string, VulResource> component_debug_sources;
    std::shared_ptr<const vulir::EmissionInputs> emission_inputs;
};
