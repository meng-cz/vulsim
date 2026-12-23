// Copyright (c) 2026 Meng Chengzhen, in Shandong University
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "scheduling_stages.hpp"
#include <set>

namespace vulmodule::scheduling {

using Signals = std::set<string>;
using Dependencies = std::map<string, Signals>; // output -> combinational inputs
using InvocationOrder = std::map<size_t, size_t>; // source offset -> evaluation position

struct ActionBody {
    Instance instance;
    ServiceEndpoint key; // Empty name selects a tick by index.
    string label;
    int64_t priority = 0;
    vector<BlockId> calls{};
    Signals reads{}, writes{}; // WIRE fields, before resolving their drivers
    size_t root = SIZE_MAX, position = 0;
};

bool overlappingFields(const string &a, const string &b);
void analyzeSignals(const Domain &domain, ActionBody &body, const CallRoutes &routes, Dependencies &signals,
                    InvocationOrder *order = nullptr);

} // namespace vulmodule::scheduling
