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

#include "schedule.hpp"
#include "transactions.hpp"
#include <unordered_map>

struct VulTestService : VulStaticReqServ {
    string cond;
    VulDebugLoc cond_debug;
    vector<string> codelines;
};

struct VulStaticTestHarnessModule {
    unordered_map<ReqServName, VulStaticReqServ> requests;
    unordered_map<ReqServName, VulTestService>   services;
    vector<ServiceCallback>                     callback_order; // resolved TestMain callbacks, including array indices
    vector<ReqServName>                         service_order; // deterministic TestMain callback order
    unordered_map<ReqServName, VulStaticQuery>  queries;

    vector<CCodeLine> test_codelines;
    VulDebugLocs test_codelines_debug;

    vector<string> includedHeaders;
    vector<string> globalCodes;
    VulDebugLocs globalCodes_debug;
};
