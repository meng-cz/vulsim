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

#include "emission_project.hpp"
#include "module/instance.hpp"
#include "component/package.hpp"
#include <unordered_map>

enum class VulComponentBackend { Simulation, RTL };

struct VulStaticProject : VulConcreteProject {
    string project_dir_path;
    std::unordered_map<string, string> global_names;
    vulcomponent::Extractions component_extractions;
    vulcomponent::Index components;
    std::map<string, vulcomponent::Files> used_components;
    std::map<string, std::filesystem::path> component_debug_paths;
    string component_report;

    // Analysis IDs are assigned after prototype expansion, before any child
    // is visited. Static preorder indices belong to a separate ID space.
    using SelectionPtr = std::shared_ptr<const vulcomponent::Selection>;
    std::map<VulInstanceID, SelectionPtr> selections;
    SelectionPtr selection(const VulStaticModuleInstance &instance) const {
        auto it = selections.find(instance.instance_id);
        return it == selections.end() ? nullptr : it->second;
    }
};

// Compatibility entry points for callers with an already elaborated tree.
struct PipelineTimingConfig;
namespace vulir {
struct EmitOptions;
void emitSim(VulStaticProject &, const std::filesystem::path &, const EmitOptions &);
void emitRtl(VulStaticProject &, const std::filesystem::path &, const EmitOptions &, const PipelineTimingConfig &);
}
