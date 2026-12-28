#pragma once
#include "code_codec.hpp"
#include <json/json.hpp>

namespace vulir {
// External code payloads enter through readCodeJson. No implicit JSON-to-Code conversion.
nlohmann::json parseStrictJson(std::string_view bytes);
Code readCodeJson(const nlohmann::json &value, const string &path, bool allowPlain = false);
nlohmann::json writeCodeJson(std::string_view plain, CodePolicy policy = CodePolicy::Auto,
                             const string &path = {});
void readDocumentCodes(nlohmann::json &doc, int version, const string &path, bool snapshot = false);
void writeDocumentCodes(nlohmann::json &doc, const string &path = {});
} // namespace vulir
