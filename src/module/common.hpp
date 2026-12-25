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

#include "vulir/source_ref.hpp"
#include <cstdint>
#include <string>
#include <vector>

using std::string;
using std::vector;

using ModuleName = string;
using ReqServName = string;
using ArgName = string;
using InstanceName = string;
using CCodeLine = string;
using VulInstanceID = uint32_t;
using VulLogicBlockID = uint32_t;

struct VulDebugLoc {
    string file;
    uint32_t line = 0;   // 1-based original source line, 0 means generated/unknown
    uint32_t column = 0; // 1-based original source column, 0 means unknown

    bool valid() const;
};

struct VulDebugLine {
    uint32_t generated_line = 0; // 1-based line in emitted file
    VulDebugLoc source;
};

using VulDebugLocs = vector<VulDebugLoc>;
using VulDebugLines = vector<VulDebugLine>;

enum class VulRegisterRole { Ordinary, Input, Output, InputValid, OutputValid };
bool pipelineInput(VulRegisterRole role);
bool pipelineOutput(VulRegisterRole role);
