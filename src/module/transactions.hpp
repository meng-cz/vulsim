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

#include "common.hpp"
#include "bundlelib.h"
#include "vulir/model.hpp"
#include <cstddef>
#include <optional>
#include <utility>

enum class VulReqServParamKind {
    Arg,
    Resp,
};

struct VulReqServParamRef {
    VulReqServParamKind kind = VulReqServParamKind::Arg;
    std::size_t index = 0;

    bool operator==(const VulReqServParamRef &) const = default;
};

// Preserve the interleaved VULIR fields until their types are evaluated.
struct VulBoundPort {
    string name;
    vector<string> port_dims;
    vector<vulir::Field> fields;
    bool has_handshake = false;
};

struct VulTempServ : VulBoundPort {
    bool is_declaration = false;
    string priority;
    string cond;
    vector<string> codelines;
    VulDebugLocs codelines_debug;
    VulDebugLoc cond_debug;
};

struct VulTempQuery {
    bool is_declaration = false;
    std::optional<bool> debug;
    VulDebugLoc source_loc;
    string name;
    string ret_type;
    vector<string> codelines;
    VulDebugLocs codelines_debug;
};

struct VulStaticArg {
    ArgName     name;
    VulStaticTypeSignature type;
};

struct VulStaticReqServ {
    ReqServName name;
    bool is_arrayed = false;
    ConfigRealValue array_size = 1;
    vector<ConfigRealValue> port_dims;
    vector<VulStaticArg> args;
    vector<VulStaticArg> rets;
    vector<VulReqServParamRef> param_order;
    bool has_handshake;

    bool match(const VulStaticReqServ &a) const;
    string signatureArgNameList() const;
    string signatureArgTypeOnly() const;
    string signatureArgOnly() const;
    string returnType() const;
    string signatureNoRetType(const string name_prefix = "") const;
    string signatureFull(const string name_prefix = "") const;
};

VulStaticReqServ staticalizeReqServ(const VulBoundPort &item, const VulStaticConfigLib &config_lib);

struct VulStaticQuery {
    ReqServName name;
    VulStaticTypeSignature ret_type;
    bool debug = false;
};
