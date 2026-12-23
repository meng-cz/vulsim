// Copyright (c) 2026 Meng Chengzhen, in Shandong University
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

#include "errormsg.hpp"

#include <array>
#include <filesystem>
#include <span>
#include <string_view>

inline constexpr std::array<std::string_view, 15> VulLibFiles = {
    "vullib.h",
    "common.h",
    "fixint.hpp",
    "collections/idpool.hpp",
    "collections/linkedlist.hpp",
    "collections/map.hpp",
    "memory/ram.hpp",
    "memory/storage.hpp",
    "queues/asyncqueue.hpp",
    "queues/priorityqueue.hpp",
    "queues/queue.hpp",
    "runtime/main.cpp",
    "runtime/pipeline.hpp",
    "runtime/trace.hpp",
    "runtime/vcdrecord.hpp",
};

inline constexpr std::array<std::string_view, 7> VulRTLLibFiles = {
    "collections/idpool.sv",
    "collections/linkedlist.sv",
    "collections/map.sv",
    "memory/ram_generic.sv",
    "queues/asyncqueue.sv",
    "queues/priorityqueue.sv",
    "queues/queue.sv",
};

inline constexpr std::array<std::string_view, 2> VulRTLDriverHeaders = {
    "fixint.hpp",
    "common.h",
};

inline constexpr std::array<std::string_view, 1> VulJournalHeaders = {"runtime/journal.hpp"};

inline constexpr std::array<std::string_view, 1> VulTestHeaders = {"vul_test.hpp"};

inline constexpr std::array<std::string_view, 2> VulEscapedHeaders = {
    "defhelper.hpp",
    "run.hpp",
};

inline void copyVulLibFiles(const std::filesystem::path &library, const std::filesystem::path &output,
                            std::span<const std::string_view> files) {
    namespace fs = std::filesystem;
    if (!fs::is_directory(library))
        throw VulException("Library directory does not exist: " + library.string());
    for (auto relative : files) {
        const auto source = library / relative;
        if (!fs::is_regular_file(source))
            throw VulException("Runtime library file does not exist: " + source.string());
        // Preserve include paths, but keep main.cpp and standalone RTL at the output root.
        const bool standalone = source.extension() == ".cpp" || source.extension() == ".sv";
        const auto target = standalone ? output / source.filename() : output / relative;
        fs::create_directories(target.parent_path());
        fs::copy_file(source, target);
    }
}
