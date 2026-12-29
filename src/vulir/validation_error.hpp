#pragma once

#include "diagnostic.hpp"
#include "errormsg.hpp"
#include <utility>

namespace vulir::detail {
// Keep the exception text and source context used by the command line while
// exposing structured data to library clients.
struct ValidationError final : VulException {
    Diagnostic detail;

    explicit ValidationError(Diagnostic d)
        : VulException(string(d.name()) + (d.path.empty() ? "" : " at " + d.path) + ": " + d.message),
          detail(std::move(d)) {}
};
} // namespace vulir::detail
