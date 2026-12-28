#pragma once

#include "diagnostic.hpp"
#include "target.hpp"
#include <filesystem>
#include <set>
#include <utility>

namespace vulir {
// Editable is the invariant maintained by execute/undo/redo. Stronger
// guarantees belong to a particular evaluation, never to the document.
enum class ProjectState { Editable, Valid, Buildable };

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

struct GeneratedFiles : ProjectStatus {
    std::map<string, string> files; // normalized relative path -> binary-safe contents
    std::set<string> executables;
};

class ArtifactSink {
protected:
    ArtifactSink() = default;
public:
    virtual ~ArtifactSink() = default;
    virtual std::filesystem::path destination() const { return {}; }
    virtual void publish(GeneratedFiles) {}
};
class DirectorySink final : public ArtifactSink {
    std::filesystem::path path_;
public:
    explicit DirectorySink(std::filesystem::path path) : path_(std::filesystem::absolute(path)) {}
    std::filesystem::path destination() const override { return path_; }
};
class MemorySink final : public ArtifactSink {
public:
    GeneratedFiles output;
    void publish(GeneratedFiles result) override { output = std::move(result); }
};
} // namespace vulir
