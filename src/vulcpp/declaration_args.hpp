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

#include "../cppparse.hpp"

// Convert the public declaration syntax to the handlers' required positional
// prefix followed by canonical named attributes. Omitted attributes stay omitted
// so an implicit handshake remains distinguishable from handshake=false.
cppparse::MacroEntry normalizeDeclaration(const cppparse::MacroEntry &entry, const std::string &location = "");
