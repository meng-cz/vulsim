#pragma once

#include <cstdlib>
#include <filesystem>
#include <string>

namespace vulir {

// Resolve explicit relative paths before entering a temporary build directory.
// Preserve the executable name (clang++ and clang can be the same symlink).
inline std::string cxxCompiler() {
    const char *value = std::getenv("VUL_CXX");
    if (!value || !*value) return "clang++-18";
    const std::filesystem::path path(value);
    return path.has_parent_path() ? std::filesystem::absolute(path).string() : value;
}

// Generated Bash scripts select the compiler at build time, before cd.
inline constexpr char cxxCompilerScript[] = R"SH(compiler=$(type -P -- "${VUL_CXX:-clang++-18}") || {
    echo "C++ compiler not found or not executable: ${VUL_CXX:-clang++-18} (set VUL_CXX)" >&2
    exit 127
}
if [[ $compiler != /* ]]; then compiler=$PWD/$compiler; fi
)SH";

} // namespace vulir
