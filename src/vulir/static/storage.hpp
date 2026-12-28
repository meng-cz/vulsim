#pragma once

#include <filesystem>
#include <memory>
#include <string_view>

namespace vulir::statics {
std::shared_ptr<const std::filesystem::path> temporaryDirectory(const std::filesystem::path &base);
std::string digest(std::string_view bytes);
} // namespace vulir::statics
