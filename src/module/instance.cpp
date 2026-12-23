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

#include "instance.hpp"
#include "errormsg.hpp"
#include <algorithm>

string concreteInstanceName(const string &name, const vector<ConfigRealValue> &indices) {
    if (indices.empty()) return name;
    // Rank separates a[0][1] from a__0[1] in the reserved generator namespace.
    string out = "__vul_instance_" + std::to_string(indices.size()) + "d_" + name;
    for (auto index : indices) out += "__" + std::to_string(index);
    return out;
}

bool VulStaticInstanceDecl::isArrayed() const {
    return !array_dims.empty();
}

bool VulStaticPriorityQueue::storeKey() const {
    return custom_hash || priority_bits != key_width;
}

bool VulStaticModuleInstance::clockBoundary() const {
    return clock_div > 1 || !clock_domain.empty();
}

int VulStaticModuleInstance::requestPipelineLastStage(const VulStaticPipeline &pipe) const {
    if (pipe.latency == 1) return 1;
    // Only live calls and writeback can suspend. A declared but unused
    // request, including one discarded by if constexpr, has no checkpoint.
    int last = 1;
    for (const auto &call : pipe.calls) {
        if (call.slots.empty()) continue;
        last = std::max(last, pipe.requests.at(call.name));
        if (last == pipe.latency) return last;
    }
    for (const auto &reg : registers)
        if (pipelineOutput(reg.role) &&
            std::find(pipe.endpoints.begin(), pipe.endpoints.end(), reg.name) != pipe.endpoints.end())
            return pipe.latency; // OVALID is a writeback even without an OREG.
    return last;
}

int VulStaticModuleInstance::maxRequestPipelineLatency() const {
    int maximum = 0;
    for (const auto &pipe : pipelines)
        if (!pipe.requests.empty()) maximum = std::max(maximum, requestPipelineLastStage(pipe));
    for (const auto &child : children)
        if (!child->clockBoundary()) maximum = std::max(maximum, child->maxRequestPipelineLatency());
    return maximum;
}

VulDebugLoc VulStaticModuleInstance::declaration(const string &name) const {
    auto it = declaration_locs.find(name);
    return it == declaration_locs.end() ? VulDebugLoc{} : it->second;
}

shared_ptr<VulStaticModuleInstance> VulStaticModuleInstance::requireParent() const {
    auto p = parent.lock();
    if (!p) throw VulException("Missing parent for module " + module_name);
    return p;
}

vector<string> VulStaticModuleInstance::normalizedInstancePath() const {
    vector<string> out;
    out.reserve(instance_path.size());
    visitToRoot([&](const auto &node) {
        if (!node.instance_decl_name.empty() && !node.instance_array_indices.empty()) {
            out.push_back(node.instance_decl_name);
        } else if (!node.instance_path.empty()) {
            out.push_back(node.instance_path.back());
        }
    });
    std::reverse(out.begin(), out.end());
    return out;
}

string VulStaticModuleInstance::concatInstancePath(const string &sep, bool include_topsim) const {
    auto path = instance_path;
    visitToRoot([&](const auto &node) {
        if (node.instance_path.empty()) return;
        string segment = node.instance_decl_name.empty() ? node.instance_path.back() : node.instance_decl_name;
        for (auto index : node.instance_array_indices) segment += "[" + std::to_string(index) + "]";
        path.at(node.instance_path.size() - 1) = segment;
    });
    string out;
    size_t begin = !include_topsim && !path.empty() && path.front() == "sim" ? 1 : 0;
    for (size_t i = begin; i < path.size(); ++i) out += (out.empty() ? "" : sep) + path[i];
    return out;
}

bool VulStaticModuleInstance::inArray() const {
    if (!instance_array_indices.empty()) return true;
    auto p = parent.lock();
    return p && p->inArray();
}

string VulStaticModuleInstance::definitionSuffix() const {
    return definition_variant ? "__v" + std::to_string(definition_variant) : "";
}

string VulStaticModuleInstance::simClassName() const {
    string name = module_name;
    for (const auto &inst : normalizedInstancePath()) {
        name += "_" + inst;
    }
    return name;
}

string VulStaticModuleInstance::simConcreteClassName() const {
    return simClassName() + definitionSuffix();
}

string VulStaticModuleInstance::rtlConcreteClassName() const {
    return simConcreteClassName();
}

namespace {
string generatedPath(const VulStaticModuleInstance &module) {
    string path;
    for (const auto &name : module.normalizedInstancePath()) path += "/" + name;
    return path.substr(1);
}
} // namespace

string VulStaticModuleInstance::simDeclPath() const {
    return generatedPath(*this) + ".decl.hpp";
}

string VulStaticModuleInstance::simImplPath() const {
    return generatedPath(*this) + ".impl.hpp";
}

string VulStaticModuleInstance::rtlHlsPath() const {
    return generatedPath(*this) + ".logic.cpp";
}

string VulStaticModuleInstance::rtlSvPath() const {
    return generatedPath(*this) + ".sv";
}

string VulStaticModuleInstance::rtlConcreteHlsPath() const {
    return generatedPath(*this) + definitionSuffix() + ".logic.cpp";
}

string VulStaticModuleInstance::rtlConcreteSvPath() const {
    return generatedPath(*this) + definitionSuffix() + ".sv";
}
