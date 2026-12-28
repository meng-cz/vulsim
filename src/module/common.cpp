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

#include "connections.hpp"
#include "schedule.hpp"
#include "errormsg.hpp"
#include <tuple>

bool VulDebugLoc::valid() const {
    return !file.empty() && line != 0;
}

bool pipelineInput(VulRegisterRole role) {
    return role == VulRegisterRole::Input || role == VulRegisterRole::InputValid;
}

bool pipelineOutput(VulRegisterRole role) {
    return role == VulRegisterRole::Output || role == VulRegisterRole::OutputValid;
}

vector<string> VulClockPlan::testConstants() const {
    if (sources.size() > 64)
        throw VulException("At most 64 independent clock sources (including root) fit the test clock mask");
    vector<string> code;
    unsigned bit = 1;
    for (const auto &[name,id] : sources)
        code.push_back("static constexpr uint64_t CLK_" + name + " = 1ULL << " +
                       std::to_string(id ? bit++ : 0) + ";\n");
    return code;
}

uint32_t VulClock::resetCounter() const {
    return phase ? divisor - phase : 0;
}

const string &VulConnIndexExpr::toString() const {
    return expr;
}

string VulReqServConnection::toString() const {
    auto endpoint = [](const string &instance, const string &base, const vector<VulConnIndexExpr> &indices,
                       const string &name) {
        string side = "'" + (indices.empty() ? instance : base) + "'";
        for (const auto &idx : indices) side += "[" + idx.toString() + "]";
        return side + ".'" + name + "'";
    };
    return endpoint(req_instance, req_instance_base, req_indices, req_name) + " -> " +
           endpoint(serv_instance, serv_instance_base, serv_indices, serv_name);
}

bool operator==(const VulReqServConnection &a, const VulReqServConnection &b) {
    return std::tie(a.req_instance, a.req_name, a.req_instance_base, a.req_indices,
                    a.serv_instance, a.serv_name, a.serv_instance_base, a.serv_indices) ==
           std::tie(b.req_instance, b.req_name, b.req_instance_base, b.req_indices,
                    b.serv_instance, b.serv_name, b.serv_instance_base, b.serv_indices);
}
