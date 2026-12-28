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

#include "convert.hpp"
#include "vulir/operations.hpp"

namespace vulcpp {
using Project = vulir::Project;

Project readProject(const std::string &project_dir, const std::string &top_file_path,
                    const std::string &main_file_path, Search search = {});
void readHeaders(Project &, const std::vector<std::filesystem::path> &headers,
                 const std::vector<std::string> &extra_headers);
} // namespace vulcpp
