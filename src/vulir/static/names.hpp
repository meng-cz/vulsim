#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace vulir::statics {
// The planner, external symbol checks and emitters must reserve the same
// spelling. Variant zero always keeps the unsuffixed name.
inline constexpr char variantPrefix[] = "__v";

inline std::string variantName(std::string base, std::size_t variant) {
    if (variant) base += variantPrefix + std::to_string(variant);
    return base;
}

inline std::string definitionBase(std::string module, const std::vector<std::string> &normalizedPath) {
    for (const auto &name : normalizedPath) module += "_" + name;
    return module;
}

// The driver sees one header pair per canonical path, shared by its variants.
inline std::string generatedPath(const std::vector<std::string> &normalizedPath) {
    std::string path;
    for (const auto &name : normalizedPath) path += "/" + name;
    return path.substr(1);
}

inline std::string simDeclPath(const std::vector<std::string> &normalizedPath) {
    return generatedPath(normalizedPath) + ".decl.hpp";
}

inline std::string simImplPath(const std::vector<std::string> &normalizedPath) {
    return generatedPath(normalizedPath) + ".impl.hpp";
}
} // namespace vulir::statics
