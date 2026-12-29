#pragma once
#include "draft_host.hpp"

namespace vulhost {
class Session : private DraftHost {
public:
    explicit Session(const Input &input);
    void generate(const std::string &backend, const std::filesystem::path &out) const;
    std::string exportSnapshot(const std::string &backend, const std::filesystem::path &out) const;
    std::string exportStatic(const std::string &backend, const std::filesystem::path &out) const;
};

void replay(const std::filesystem::path &snapshot, const std::filesystem::path &out);
void buildStatic(const std::filesystem::path &snapshot, const std::filesystem::path &out);
} // namespace vulhost
