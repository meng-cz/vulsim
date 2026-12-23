// Copyright (c) 2026 Meng Chengzhen, in Shandong University
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "schedule.hpp"

namespace vulmodule {
// The same marker is used by lowering, the optional simulator instrumenter
// and --explain. Keep extra observability out of the synthesized datapath.
inline constexpr std::string_view stageStop = "{ __vul_sp_stop = true; return; }";

inline VulDebugLocs stageStopSites(const VulTickBlock &tick, vector<string> *instrumented = nullptr) {
    VulDebugLocs sites;
    if (instrumented) *instrumented = tick.codelines;
    for (size_t i = 0; i < tick.codelines.size(); ++i) {
        const auto &line = tick.codelines[i];
        size_t delta = 0;
        for (size_t start = line.find(stageStop); start != string::npos;
             start = line.find(stageStop, start + stageStop.size())) {
            auto loc = i < tick.codelines_debug.size() ? tick.codelines_debug[i] : tick.declaration_loc;
            sites.push_back(loc);
            if (instrumented) {
                const string mark = " __vul_sp_stall_site = " + std::to_string(sites.size()) + ";";
                (*instrumented)[i].insert(start + delta + 1, mark);
                delta += mark.size();
            }
        }
    }
    return sites;
}
} // namespace vulmodule
