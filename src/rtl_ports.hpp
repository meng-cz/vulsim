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

#include "vulir/static/ports.hpp"

namespace rtlgen::detail {
using vulir::statics::AsyncPin;
using vulir::statics::asyncPortBase;
using vulir::statics::asyncPins;
using vulir::statics::reqservVldPort;
using vulir::statics::reqservRdyPort;
using vulir::statics::reqservArgPort;
using vulir::statics::queryPort;
} // namespace rtlgen::detail
