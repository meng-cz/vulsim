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

#include "common.hpp"

enum class VulConnIndexKind {
    ConstantExpr,
    LoopVar,
    GeneralExpr,
    Wildcard,
};

struct VulConnIndexExpr {
    VulConnIndexKind kind = VulConnIndexKind::ConstantExpr;
    int32_t loop_dim = -1; // 0 for '$', 1 for '?'
    string expr; // original constant/general expression or "*" for wildcard
    const string &toString() const;
    bool operator==(const VulConnIndexExpr &) const = default;
};

struct VulReqServConnection {
    InstanceName    req_instance;
    ReqServName     req_name;       // should be ServiceName when req_instance is TopInterface
    InstanceName    req_instance_base;
    vector<VulConnIndexExpr> req_indices;
    InstanceName    serv_instance;
    ReqServName     serv_name;      // should be RequestName when serv_instance is TopInterface
    InstanceName    serv_instance_base;
    vector<VulConnIndexExpr> serv_indices;

    int64_t req_port_index = -1;
    int64_t serv_port_index = -1;
    VulDebugLoc source_loc;
    vulir::SourceRef source;

    string toString() const;
};

bool operator==(const VulReqServConnection &a, const VulReqServConnection &b);
