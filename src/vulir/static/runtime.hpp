#pragma once

#include "vullib.hpp"
#include <set>
#include <string>

namespace vulir::statics {
// Shared by legacy replay capture, static capture and offline validation.
inline std::set<std::string> runtimeFiles(bool sim, bool journal, bool test_api) {
    std::set<std::string> paths;
    auto add = [&](const auto &files) {
        for (auto path : files) paths.insert("vullib/" + std::string(path));
    };
    if (sim) add(VulLibFiles);
    else {
        add(VulRTLLibFiles);
        add(VulRTLDriverHeaders); // Also read by RTLzz in release mode.
    }
    if (journal) add(VulJournalHeaders);
    if (test_api) add(VulTestHeaders);
    return paths;
}
} // namespace vulir::statics
