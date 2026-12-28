#pragma once

#include "operations.hpp"
#include "emission.hpp"
#include "project.h"

namespace vulir {
namespace detail { struct Archive; }
class DesignView {
    std::shared_ptr<const string> json_;
    friend struct Analysis;
    explicit DesignView(std::shared_ptr<const string> canonical) : json_(std::move(canonical)) {}
public:
    // Import a saved view. Legacy ready fragments are plain strings.
    explicit DesignView(string json);
    const string &json() const { return *json_; }
};
// The optional entry replaces the entire selection for this call only.
// The backend override applies to analysis. Each generator sets its own.
struct BuildOptions : EmitOptions {
    optional<Entry> entry;
    optional<VulComponentBackend> backend;
    vector<Binding> topActuals;
    vulcomponent::Imports imports;
    vulcomponent::PackageReader packages;
    std::filesystem::path config_dir = "config";
    std::ostream *explain = nullptr;
    bool require_reachable = false;
    // Optional generation token for host-managed providers (e.g. an editor buffer store).
    std::function<uint64_t()> providerVersion;
    detail::Archive *archive = nullptr;

    VulComponentBackend backendFor(const Document &doc) const {
        const auto &selected = entry ? entry : doc.entry;
        return backend.value_or(selected && selected->harness ?
            VulComponentBackend::Simulation : VulComponentBackend::RTL);
    }
};

// A snapshot of the highest state reached for this request. A failed
// generation may have passed all semantic checks. No result is reused
// across edits, undo/redo, different options or changes to dependencies.
struct ProjectStatus {
    ProjectState state = ProjectState::Editable;
    Diagnostic status;
    optional<Entry> entry;
    optional<vulcomponent::BuildTarget> target;
    uint64_t requestId = 0; // Process-local, never part of a snapshot or cache key.
    bool ok() const noexcept { return status.ok(); }
};

struct EffectiveActual {
    string form, value;
    bool request = false, harness = false;
    bool isDefault() const { return !request && !harness; }
};
using EffectiveActuals = std::map<string, EffectiveActual>;

enum class NavigationKind { Instance, Port, Connection, AsyncConnection };
struct NavigationRecord {
    NavigationKind kind;
    vector<string> path;
    vector<vector<int64_t>> coordinates;
    string name;
    SourceRef declaration, definition;
    bool top = false, synthetic = false;
    string from, to;
    int64_t fromIndex = -1, toIndex = -1;
};
struct Navigation {
    optional<uint64_t> revision;
    uint64_t requestId;
    string snapshotId;
    vector<NavigationRecord> records;
    vector<size_t> find(const SourceRef &source) const;
    const NavigationRecord &at(size_t index) const { return records.at(index); }
};

struct Analysis : ProjectStatus {
    uint64_t revision = 0;
    Navigation navigation() const;
    VulStaticProject project;
    EffectiveActuals actuals;
    DesignView view() const;
    vector<string> reachable, unreachable; // module unit IDs in document order
};

struct GeneratedFiles : ProjectStatus {
    std::map<string, string> files; // normalized relative path -> binary-safe contents
    std::set<string> executables;
};

// The combined dispatcher is only linked by clients that need both backends.
// Single-backend clients can read the same status directly from their result.
inline ProjectStatus Project::assess(ProjectState requested, const BuildOptions &options) const {
    switch (requested) {
        case ProjectState::Editable:
            return {ProjectState::Editable, checkFormat(), document().entry};
        case ProjectState::Valid:
            return analyze(options);
        case ProjectState::Buildable:
            if (options.backendFor(document()) == VulComponentBackend::Simulation)
                return simgen(options);
            return rtlgen(options);
    }
    return {ProjectState::Editable, failure(ErrorCode::IR_UNSUPPORTED, "Unknown project state")};
}

inline ProjectStatus Project::assess(ProjectState requested) const {
    return assess(requested, {});
}

void bindComponentHeader(VulStaticProject &, UnitView);
void bindHeaders(VulStaticProject &, const Design &);

// The in-memory Core entry. A complete project needs no module provider.
// The text driver supplies a lazy provider for its project search path.
VulStaticProject elaborate(const Design &, const vulcomponent::Imports &imports = {},
                           VulComponentBackend backend = VulComponentBackend::Simulation,
                           const string &library = {}, std::ostream *explain = nullptr,
                           UnitLookup lookup = {}, vulcomponent::PackageReader packages = {},
                           const vector<Binding> &topActuals = {}, EffectiveActuals *effective = nullptr,
                           detail::Archive *archive = nullptr, std::ostream *events = nullptr);
} // namespace vulir
