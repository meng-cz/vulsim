#pragma once
#include <string>
namespace vulir {
// An empty sourceKey identifies the input document. Provider IDs are local
// to their source and must never be looked up in the input document.
struct SourceRef {
    std::string sourceKey, unitId, nodeId;
    bool operator==(const SourceRef &) const = default;
};
}
