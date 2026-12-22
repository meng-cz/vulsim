#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <variant>

// Optional diagnostic sidecar. Values describe lookups actually performed
// during elaboration, including short-circuiting and nested intrinsic calls.
struct VulBindingRecord {
    using Value = std::variant<std::int64_t, bool, std::string>;
    std::string origin, expression, file, alias;
    std::uint32_t line = 0, column = 0;
    std::int64_t coordinate_axis = -1;
    std::map<std::string, Value> dependencies;
    std::shared_ptr<const VulBindingRecord> replaces;
};

using VulBindingTrace = std::map<std::string, VulBindingRecord>;
