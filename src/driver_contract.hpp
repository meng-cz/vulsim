#pragma once

#include <string>
#include <vector>

// Preprocessor-visible parts of the driver ABI. The input collector and the
// emitters use the same names, include order and default build settings.
namespace vulir::driver {
using Lines = std::vector<std::string>;
inline constexpr char standard[] = "-std=c++20";
inline constexpr char projectHeader[] = "header.hpp";
inline constexpr char simMain[] = "VulTestMain.hpp";
inline constexpr char rtlMain[] = "VulTestMain.cpp";
inline constexpr char rtlObjects[] = "obj_dir";
inline constexpr char testApi[] = "#include \"vul_test.hpp\"\n";

inline const char *simOptimization(bool release) { return release ? "-O3" : "-O2"; }

// Verilator --cc --exe --build defaults for the non-tracing driver.
// VM_* are defined, even when zero. Keep #if and #ifdef distinct.
inline constexpr char rtlOptimization[] = "-Os";
inline constexpr const char *rtlMacros[] = {
    "VM_COVERAGE=0", "VM_SC=0", "VM_TRACE=0", "VM_TRACE_FST=0", "VM_TRACE_VCD=0"
};

inline std::string rtlClass(const std::string &top) { return "V" + top; }
inline std::string rtlHeader(const std::string &model) { return model + ".h"; }
inline std::string include(const std::string &name) { return "#include \"" + name + "\"\n"; }

inline void appendProjectIncludes(Lines &out) {
    out.insert(out.end(), {include("common.h"), include("fixint.hpp"), "\n"});
}

inline void appendSimIncludes(Lines &out) {
    out.insert(out.end(), {include("common.h"), include(projectHeader), include("vullib.h")});
}

inline void appendDeclarationIncludes(Lines &out, bool mixed, bool scheduled, const Lines &headers) {
    appendSimIncludes(out);
    if (mixed) out.push_back("#include <variant>\n");
    if (scheduled) out.push_back(include("runtime/pipeline.hpp"));
    out.insert(out.end(), {"#include <stdexcept>\n", "\n"});
    for (const auto &name : headers) out.push_back(include(name));
}

inline void appendSimPrelude(Lines &out, bool journal, const std::string &top) {
    if (journal) out.push_back(include("runtime/journal.hpp"));
    out.push_back("#include <cassert>\n");
    appendSimIncludes(out);
    out.insert(out.end(), {"\n", include(top), "\n"});
}

inline void appendRtlPrelude(Lines &out, const std::string &model, bool withVerilator = true) {
    out.insert(out.end(), {"#include <array>\n", "#include <cassert>\n", "#include <cstddef>\n",
                           "#include <cstdint>\n", "#include <cstdlib>\n", "#include <type_traits>\n",
                           "\n", include("fixint.hpp")});
    if (withVerilator) out.push_back(include("verilated.h"));
    out.insert(out.end(), {include(rtlHeader(model)), "\n"});
}

inline void appendPrivateIncludes(Lines &out, const Lines &headers) {
    for (const auto &name : headers) out.push_back("#include <" + name + ">\n");
}
} // namespace vulir::driver
