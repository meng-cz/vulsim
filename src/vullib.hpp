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

#include <array>
#include <string_view>

inline constexpr std::array<std::string_view, 14> VulLibFiles = {
    "vullib.h",
    "common.h",
    "idpool.hpp",
    "priorityqueue.hpp",
    "linkedlist.hpp",
    "map.hpp",
    "queue.hpp",
    "asyncqueue.hpp",
    "ram.hpp",
    "storage.hpp",
    "pipeline.hpp",
    "fixint.hpp",
    "vcdrecord.hpp",
    "main.cpp",
};

inline constexpr std::array<std::string_view, 7> VulRTLLibFiles = {
    "ram_generic.sv",
    "idpool.sv",
    "priorityqueue.sv",
    "linkedlist.sv",
    "map.sv",
    "queue.sv",
    "asyncqueue.sv",
};

inline constexpr std::array<std::string_view, 2> VulRTLDriverHeaders = {
    "fixint.hpp",
    "common.h",
};

inline constexpr std::array<std::string_view, 2> VulEscapedHeaders = {
    "defhelper.hpp",
    "run.hpp",
};
