#pragma once

#include "diagnostic.hpp"
#include <cstddef>

namespace vulir {

// Format accepts incomplete edits. Syntax checks an assembled document.
Diagnostic checkFormat(const Document &) noexcept;
Diagnostic checkSyntax(const Document &) noexcept;

// Structural checks only. No binding, filesystem access, or behavior execution.
// A package implementation may have its interface supplied by a separate unit.
// Cross-unit references (including ROM assets) require validate(Document).
void validateUnit(const Unit &, bool external_interface = false,
                  const std::map<string, vector<Origin>> *origins = nullptr);
void validate(const Document &);

// Indices into Document::units, with document order breaking dependency ties.
vector<std::size_t> headerOrder(const Document &);

} // namespace vulir
