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

#include "vulir/declaration.hpp"
#include "module/declaration.hpp"

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace vulir {
VulDebugLoc debugLocation(const string &file, Position);
VulDebugLocs bodyDebugLocs(const string &file, const Declaration &);
void checkNestedDeclarations(const Declaration &, const string &file);
}

struct VCPPModuleContext {
    VulBoundModule temp;
    const VulBindingContext *binding = nullptr;
    unordered_map<string, string> local_names;
    struct LogicNameState {
        bool has_declaration = false;
        bool has_implementation = false;
        size_t declaration_index = 0; // Index into temp.services or temp.queries.
    };
    unordered_map<string, LogicNameState> logic_names;
    const unordered_map<string, string> *global_names = nullptr;

    string getOriginalPosition(const vulir::Position &pos) const;
    VulDebugLoc toDebugLoc(const vulir::Position &pos) const;
    VulDebugLocs bodyDebugLocs(const vulir::Declaration &entry) const;
    string macroPosition(const vulir::Declaration &entry) const;
    void declareName(const string &raw_name, const string &kind, const vulir::Declaration &entry);
    void declareLogicName(const string &raw_name, const string &kind, bool is_declaration, const vulir::Declaration &entry);
    void declareServiceName(const string &raw_name, bool is_declaration, const vulir::Declaration &entry);
};
