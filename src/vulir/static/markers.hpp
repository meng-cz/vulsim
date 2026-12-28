#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace vulir::statics {
// The same marker is used by lowering, the optional simulator instrumenter
// and --explain. Keep extra observability out of the synthesized datapath.
inline constexpr std::string_view stageStop = "{ __vul_sp_stop = true; return; }";

inline bool usesTestApi(const std::vector<std::string> &lines) {
    for (const auto &line : lines)
        if (line.find("vul_test::") != std::string::npos || line.find("VUL_EVENT") != std::string::npos ||
            line.find("VUL_EXPECT_") != std::string::npos || line.find("VUL_TRANSFER") != std::string::npos)
            return true;
    return false;
}

template<class Harness>
bool harnessUsesTestApi(const Harness &test) {
    if (usesTestApi(test.test_codelines) || usesTestApi(test.globalCodes)) return true;
    for (const auto &[_,service] : test.services)
        if (usesTestApi(service.codelines)) return true;
    return false;
}
} // namespace vulir::statics
