#include "validate.hpp"
#include <algorithm>

namespace vulir {
namespace {
bool alpha(char c) { return ('a' <= c && c <= 'z') || ('A' <= c && c <= 'Z'); }
bool alnum(char c) { return alpha(c) || ('0' <= c && c <= '9'); }

} // namespace

bool validId(const string &s) {
    return !s.empty() && s.size() <= 128 && alnum(s.front()) &&
        std::all_of(s.begin(), s.end(), [](char c) { return alnum(c) || c == '_' || c == '.' || c == ':' || c == '-'; });
}

bool validName(const string &s) {
    return !s.empty() && (alpha(s.front()) || s.front() == '_') &&
        std::all_of(s.begin(), s.end(), [](char c) { return alnum(c) || c == '_'; });
}
} // namespace vulir
