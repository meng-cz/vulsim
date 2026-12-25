#pragma once

#include "model.hpp"
#include <exception>
#include <string_view>

namespace vulir {

// Published numbers are stable across the in-memory API and its wrappers.
#define VULIR_ERROR_CODES(X) \
    X(OK, 0) \
    X(IR_SCHEMA, 1) \
    X(IR_ID, 2) \
    X(IR_SCOPE, 3) \
    X(IR_BIND, 4) \
    X(IR_CONNECT, 5) \
    X(IR_HANDSHAKE, 6) \
    X(IR_VERSION, 7) \
    X(IR_STAGE, 8) \
    X(IR_PIPE, 9) \
    X(IR_HEADER, 10) \
    X(IR_IMPORT, 11) \
    X(IR_ENTRY, 12) \
    X(IR_ORIGIN, 13) \
    X(IR_NOT_FOUND, 14) \
    X(IR_INDEX, 15) \
    X(IR_SEMANTIC, 16) \
    X(IR_GENERATION, 17) \
    X(IR_IO, 18) \
    X(IR_UNSUPPORTED, 19) \
    X(IR_INTERNAL, 20) \
    X(IR_JSON, 21) \
    X(IR_UNREACHABLE, 22) \
    X(IR_PROVIDER, 23) \
    X(IR_STALE, 24)

enum class ErrorCode : int {
#define VULIR_ENUM(name, value) name = value,
    VULIR_ERROR_CODES(VULIR_ENUM)
#undef VULIR_ENUM
};

inline const char *errorName(ErrorCode code) noexcept {
    switch (code) {
#define VULIR_NAME(name, value) case ErrorCode::name: return #name;
        VULIR_ERROR_CODES(VULIR_NAME)
#undef VULIR_NAME
    }
    return "UNKNOWN";
}
#undef VULIR_ERROR_CODES

enum class Phase { Operation, Format, Structure, Semantics, Synthesis, Generation };

struct Diagnostic {
    ErrorCode code = ErrorCode::OK;
    string message;
    string path; // JSON Pointer, empty for the document root.
    string unit_id;
    string node_id;
    Phase phase = Phase::Operation;
    vector<string> related; // JSON Pointers to conflicts or related endpoints

    string sourceKey; // Empty for the local document.
    string target, field; // Command target and argument, independent of document paths.

    bool ok() const noexcept { return code == ErrorCode::OK; }
    std::string_view severity() const noexcept { return ok() ? "ok" : "error"; }
    int number() const noexcept { return static_cast<int>(code); }
    const char *name() const noexcept { return errorName(code); }
};

Diagnostic failure(ErrorCode, string message, string path = {}, string unit_id = {},
                   string node_id = {}) noexcept;
// Bridge throwing Core / CLI paths without encoding status in error text.
[[noreturn]] void raiseDiagnostic(Diagnostic);
Diagnostic diagnose(const Document &, const std::exception &,
                    ErrorCode fallback = ErrorCode::IR_INTERNAL) noexcept;

} // namespace vulir
