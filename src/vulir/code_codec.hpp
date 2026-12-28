#pragma once
#include "model.hpp"
#include <string_view>

namespace vulir {
enum class CodePolicy { Auto, Plain, Base64 };
bool validCodeText(std::string_view text);

// Decode an external payload exactly once. The result is always plain VulCPP.
Code parseCode(std::string_view lang, std::string_view text, const string &path);
Code formatCode(std::string_view plain, CodePolicy policy = CodePolicy::Auto, const string &path = {});
} // namespace vulir
