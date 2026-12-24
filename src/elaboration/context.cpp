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

#include "context.hpp"

#include "../stringop.hpp"

using namespace stringop;

string VCPPModuleContext::getOriginalPosition(const vulir::Position &pos) const {
    if (pos.line < 0) return "unknown position";
    return "Line " + std::to_string(pos.line + 1) + ":" + std::to_string(pos.column + 1);
}

VulDebugLoc vulir::debugLocation(const string &file, Position pos) {
    if (pos.line < 0) return {};
    return {file, static_cast<uint32_t>(pos.line + 1), static_cast<uint32_t>(pos.column + 1)};
}

VulDebugLocs vulir::bodyDebugLocs(const string &file, const Declaration &entry) {
    VulDebugLocs locs;
    locs.reserve(entry.body.size());
    for (size_t i = 0; i < entry.body.size(); ++i)
        locs.push_back(debugLocation(file, i < entry.body_pos.size() ? entry.body_pos[i] : entry.pos));
    return locs;
}

VulDebugLoc VCPPModuleContext::toDebugLoc(const vulir::Position &pos) const {
    return vulir::debugLocation(temp.filepath, pos);
}

VulDebugLocs VCPPModuleContext::bodyDebugLocs(const vulir::Declaration &entry) const {
    return vulir::bodyDebugLocs(temp.filepath, entry);
}

string VCPPModuleContext::macroPosition(const vulir::Declaration &entry) const {
    return getOriginalPosition(entry.pos);
}

void VCPPModuleContext::declareName(
    const string &raw_name,
    const string &kind,
    const vulir::Declaration &entry
) {
    const string declared_name = trim(raw_name);
    const string position = macroPosition(entry);
    VulErrorContextGuard _err{
        "declaring " + kind + " name '" +
        (declared_name.empty() ? string("<empty>") : declared_name) +
        "' at " + position
    };
    if (declared_name.starts_with("__vul_"))
        throw VulException("Reserved generator name: " + declared_name);
    if (declared_name.empty()) {
        throw VulException(kind + " name cannot be empty at " + position);
    }
    auto local_iter = local_names.find(declared_name);
    if (local_iter != local_names.end()) {
        throw VulException(
            "Module scope name redefinition: '" + declared_name +
            "' was already defined as " + local_iter->second +
            ", cannot redefine as " + kind + " at " + position
        );
    }
    if (global_names != nullptr) {
        auto global_iter = global_names->find(declared_name);
        if (global_iter != global_names->end()) {
            throw VulException(
                "Module scope name conflicts with global header name: '" + declared_name +
                "' was already defined globally as " + global_iter->second +
                ", cannot define as " + kind + " at " + position
            );
        }
    }
    local_names[declared_name] = kind;
    temp.declaration_locs[declared_name] = toDebugLoc(entry.pos);
}

void VCPPModuleContext::declareServiceName(const string &raw_name, bool is_declaration,
                                          const vulir::Declaration &entry) {
    declareLogicName(raw_name, "SERVICE", is_declaration, entry);
}

void VCPPModuleContext::declareLogicName(const string &raw_name, const string &kind,
                                        bool is_declaration, const vulir::Declaration &entry) {
    const string name = trim(raw_name);
    const string position = macroPosition(entry);
    auto prior = local_names.find(name);
    if (prior == local_names.end()) {
        declareName(name, kind, entry);
    } else if (prior->second != kind) {
        throw VulException("Module scope name redefinition: '" + name + "' was already defined as " +
                           prior->second + ", cannot redefine as " + kind + " at " + position);
    }
    auto &state = logic_names[name];
    if (is_declaration) {
        if (state.has_declaration)
            throw VulException("Duplicate " + kind + " declaration for '" + name + "' at " + position);
        if (state.has_implementation)
            throw VulException(kind + " declaration for '" + name + "' must appear before its implementation at " + position);
        state.has_declaration = true;
        state.declaration_index = kind == "SERVICE" ? temp.services.size() : temp.queries.size();
    } else {
        if (state.has_implementation)
            throw VulException("Duplicate " + kind + " implementation for '" + name + "' at " + position);
        state.has_implementation = true;
    }
}
