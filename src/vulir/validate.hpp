#pragma once

#include "diagnostic.hpp"
#include <cstddef>

namespace vulir {

bool validId(const string &);
bool validName(const string &);

enum class CheckLevel { Format, Syntax, Semantics, Synthesizability };
struct DiagnosticList {
    vector<Diagnostic> diagnostics;
    bool truncated = false;
};
DiagnosticList checkAll(const Document &, CheckLevel, size_t limit);

// Format accepts incomplete edits. Syntax checks an assembled document.
Diagnostic checkFormat(const Document &) noexcept;
namespace detail {
// Same checks, using storage member names in draft JSON pointers.
Diagnostic checkDraftFormat(const Document &) noexcept;
void validateSourceFormat(const Unit &, const string &sourceKey);
}
Diagnostic checkSyntax(const Document &) noexcept;

// Structural checks only. No binding, filesystem access, or behavior execution.
// A package implementation may have its interface supplied by a separate unit.
// Cross-unit references (including ROM assets) require validate(Document).
void validateUnit(const Unit &, bool external_interface = false,
                  const std::map<string, vector<Origin>> *origins = nullptr);
// External IDs are scoped to the provider, even before binding.
void validateSourceUnit(const Unit &, const string &sourceKey, bool external_interface = false,
                        const std::map<string, vector<Origin>> *origins = nullptr);
void validate(const Document &);

// Indices into Document::units, with document order breaking dependency ties.
vector<std::size_t> headerOrder(const Document &);

} // namespace vulir
