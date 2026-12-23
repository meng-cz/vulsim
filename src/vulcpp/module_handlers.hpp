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

#include "context.hpp"

#include <memory>
#include <unordered_map>

class VCPPModuleHandler {
public:
    virtual ~VCPPModuleHandler() = default;
    virtual void run(VCPPModuleContext &context, const cppparse::MacroEntry &entry) = 0;
    virtual string name() const = 0;
};

class VCPPModuleHandlerRegistry {
public:
    static VCPPModuleHandlerRegistry& instance();
    bool register_handler(std::unique_ptr<VCPPModuleHandler> handler);
    void run(VCPPModuleContext &context, const cppparse::MacroEntry &entry);

private:
    // Reference handlers in other translation units explicitly so the static
    // linker includes them even when no other symbols are used from that file.
    VCPPModuleHandlerRegistry() { registerAsyncHandlers(); registerStagedHandlers(); }
    void registerStagedHandlers();
    void registerAsyncHandlers();
    std::unordered_map<std::string, std::unique_ptr<VCPPModuleHandler>> handlers_;
};

template <typename T>
class VCPPModuleAutoRegisterHandler {
public:
    explicit VCPPModuleAutoRegisterHandler() {
        VCPPModuleHandlerRegistry::instance().register_handler(std::make_unique<T>());
    }
};
