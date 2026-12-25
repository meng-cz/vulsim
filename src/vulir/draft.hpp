#pragma once
#include "validate.hpp"
#include <string_view>
namespace vulir {
template<class T> struct DraftResult {
    Diagnostic status;
    optional<T> value;
    bool ok() const { return status.ok(); }
};
DraftResult<string> encodeDraft(const Document &);
DraftResult<Document> decodeDraft(std::string_view);
} // namespace vulir
