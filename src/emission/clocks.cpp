#include "headers.hpp"
#include "module/schedule.hpp"
#include "errormsg.hpp"

vector<string> emission::testConstants(const VulClockPlan &plan) {
    if (plan.sources.size() > 64)
        throw VulException("At most 64 independent clock sources (including root) fit the test clock mask");
    vector<string> code;
    unsigned bit = 1;
    for (const auto &[name,id] : plan.sources)
        code.push_back("static constexpr uint64_t CLK_" + name + " = 1ULL << " +
                       std::to_string(id ? bit++ : 0) + ";\n");
    return code;
}
