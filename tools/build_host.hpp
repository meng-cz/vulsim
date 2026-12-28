#pragma once
#include "vulir/project.hpp"

namespace vulhost {
struct Input {
    std::string ir, main, top, project;
    std::vector<std::string> components, libraries;
    std::map<std::string, std::string> assets, headers;
};

class Session {
    vulir::Project project_;
    vulcomponent::Imports imports_;
    std::filesystem::path bin_, header_root_;
    std::map<std::string, std::filesystem::path> headers_;
    std::shared_ptr<const std::filesystem::path> resources_;

    vulir::BuildOptions options(const std::string &backend, const std::filesystem::path &out) const;
public:
    explicit Session(const Input &input);
    void generate(const std::string &backend, const std::filesystem::path &out) const;
    std::string exportSnapshot(const std::string &backend, const std::filesystem::path &out) const;
    std::string exportStatic(const std::string &backend, const std::filesystem::path &out) const;
};

void replay(const std::filesystem::path &snapshot, const std::filesystem::path &out);
void buildStatic(const std::filesystem::path &snapshot, const std::filesystem::path &out);
} // namespace vulhost
