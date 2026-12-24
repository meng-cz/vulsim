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
#include <iosfwd>
#include <map>
#include <memory>
#include <utility>

struct VulLogicBlock {
    vector<string> codelines;
    vector<string> cond_codelines;
    VulDebugLocs codelines_debug;
    VulDebugLocs cond_codelines_debug;
    VulLogicBlockID block_id; // instance-unique block id, assigned during module tree construction
    int32_t priority = 0; // only for service logic block, larger value means higher priority, default 0
    bool with_priority = false; // whether the priority is specified by user
};

struct VulTickBlock {
    vector<string> codelines;
    VulDebugLocs codelines_debug;
    vector<ReqServName> external_requests; // synthetic TestMain sources, in declaration order
    VulDebugLoc declaration_loc;
    string staged_pipeline, stage_name; // Empty for an ordinary tick.
};

// A domain with explicit stages can interleave different ticks of an
// instance with its children. The harness invokes these actions directly.
struct VulScheduledAction {
    VulInstanceID instance;
    size_t index;
    bool fixed_pipeline;
};

// Clock zero is the existing top-level clk. Every derived clock follows
// its parent in this table, so edge computation never needs recursion.
struct VulClock {
    uint32_t parent, source, divisor;
    uint32_t phase = 0;
    uint32_t resetCounter() const;
};

struct VulClockPlan {
    vector<VulClock> clocks{{0,0,1}};
    std::map<string, uint32_t> sources{{"root",0}};
    vector<string> testConstants() const;
};

struct VulQueueClocks {
    uint32_t writer, reader;
    bool cdc;
};

using ServiceEndpoint = std::pair<ReqServName, uint32_t>;
struct ServiceCallback {
    ServiceEndpoint endpoint;
    bool on_execute = false; // TICK_IMPL and PIPELINE callbacks wait for sim_execute().
};

struct VulStaticModuleInstance;
// A hardware-only synthetic root has open top-level pins. A real test
// harness may have neither a source filename nor any callback declarations.
void setupUpdateSequence(std::shared_ptr<VulStaticModuleInstance> &top, vector<ServiceCallback> &callbacks,
                         std::ostream *explain = nullptr, bool hardware_only = false);
