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

#include "errormsg.hpp"

namespace vulir::statics {
using std::vector;

struct AsyncPin {
    string name;
    uint32_t width;
    bool input;
    string type;
};

inline string asyncPortBase(const string &name) { return "__vul_async_port_" + name + "_"; }
inline vector<AsyncPin> asyncPins(bool enq, uint32_t lanes, uint32_t bits) {
    if (!lanes || !bits) throw VulException("ASYNC port requires resolved type and width");
    if (bits > UINT32_MAX / lanes) throw VulException("ASYNCQUEUE packed data width overflow");
    const auto total = lanes * bits;
    vector<AsyncPin> result{{"count", 8, true, "uint8_t"}, {"fire", 1, false, "bool"},
                       {"data", total, !enq, "Int<" + std::to_string(total) + ">"}};
    if (enq) result.push_back({"mask", lanes, false, "Int<" + std::to_string(lanes) + ">"});
    return result;
}

inline string reqservVldPort(const string &reqserv_name) {
    return reqserv_name + "__vld__";
}

inline string reqservRdyPort(const string &reqserv_name) {
    return reqserv_name + "__rdy__";
}

inline string reqservArgPort(const string &reqserv_name, const string &arg_name) {
    return reqserv_name + "_" + arg_name + "__";
}

inline string queryPort(const string &query_name) {
    return query_name + "__query__";
}

} // namespace vulir::statics
