#pragma once

#include "argparse.hpp"
#include <filesystem>
#include <stdexcept>

inline void addConfigDirectoryOption(argparse::ArgumentParser& parser) {
    parser.add_argument("-d", "--config-dir")
        .help("configuration directory (default: config next to the executable)");
}

inline std::filesystem::path configDirectory(const argparse::ArgumentParser& parser, const char* executable,
                                            const std::filesystem::path& output) {
    namespace fs = std::filesystem;
    fs::path dir;
    if (parser.is_used("--config-dir")) {
        dir = parser.get<std::string>("--config-dir");
        if (!fs::is_directory(dir))
            throw std::runtime_error("Invalid --config-dir directory: " + dir.string());
    } else {
        std::error_code ec;
        auto binary = fs::read_symlink("/proc/self/exe", ec);
        if (ec) binary = fs::weakly_canonical(fs::absolute(executable));
        dir = binary.parent_path() / "config";
    }
    // An output cleared with -f must never contain the input configuration.
    const auto root = fs::weakly_canonical(fs::absolute(output));
    dir = fs::weakly_canonical(fs::absolute(dir));
    const auto relative = dir.lexically_relative(root);
    if (!relative.empty() && *relative.begin() != "..")
        throw std::runtime_error("Output directory contains the configuration directory: " + dir.string());
    return dir;
}
