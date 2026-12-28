#pragma once

#include "model.hpp"
#include "vulir/diagnostic.hpp"

#include <set>

namespace vulir::statics {
using Json = nlohmann::json;
using std::string;
using std::vector;

void validateDefinitions(const Json &);
void validateTree(const Json &);
void validateInputs(const Json &, const Blobs &);
void validateTrace(const Json &);
std::set<string> requiredRuntime(const Json &, bool test_api);
vector<string> assembleBlock(const Json &);
vector<uint32_t> planVariants(const Json &root);

namespace defs {
Json activePins(const Json &ports, const Json &types);
int64_t numeric(const Json &);
vector<size_t> stopSites(const vector<string> &);
using Fields = std::map<string, const Json *>;

inline void require(bool ok, const string &path, const string &message, ErrorCode code = ErrorCode::IR_BIND) {
    if (!ok) raiseDiagnostic(failure(code, message, path));
}

inline const string &str(const Json &j) { return j.get_ref<const string &>(); }
inline uint32_t count(const Json &dims, const string &path) {
    uint32_t n = 1;
    for (auto d : dims.get<vector<uint32_t>>()) {
        require(d && n <= UINT32_MAX / d, path, "Dimension product overflows uint32");
        n *= d;
    }
    return n;
}

struct Scope {
    const Json &types;
    std::set<string> &used;
    std::map<string, string> visible;
    const Json &resolve(const Json &ref, const string &path) const;
    const Json &base(const Json &type, bool rejectArrays, const string &path) const;
    void declare(const Json &scope, const string &path);
};
void validateTypes(const Json &types);
void validateBindings(const Json &def, const Scope &, const string &path);
Fields validateObjects(const Scope &, const Json &, const string &);
void validateLogic(const Scope &, const Json &, const Fields &ports, const string &path);
} // namespace defs
} // namespace vulir::statics
