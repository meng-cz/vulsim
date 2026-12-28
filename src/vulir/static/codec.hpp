#pragma once

#include "vulir/document_json.hpp"
#include "model.hpp"

namespace vulir::statics {
// First validate the wire representation without interpreting code payloads.
void checkStaticShape(const nlohmann::json &);
// After checkStaticShape and digest verification, resolve typed references
// and decode every Code exactly once in a private copy of the same document.
void normalizeStatic(nlohmann::json &);
// Construct the same immutable model from a producer's in-memory records
// or a package after its shape and original digest have been verified.
StaticProject decodeProject(nlohmann::json wire);
} // namespace vulir::statics
