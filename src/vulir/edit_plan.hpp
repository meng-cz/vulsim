#pragma once
#include "load_units.hpp"
#include "schema.hpp"

namespace vulir {
enum class Coverage { Complete, LoadedStructureOnly };
enum class FailureStage { None, Revision, Plan, Operation, Format, Provider, History };
struct PlacementInfo {
    string parentId, list;
    size_t index;
    bool operator==(const PlacementInfo &) const = default;
};
struct Movement { string id; PlacementInfo before, after; };
struct ChangeSet {
    vector<string> added, removed, modified;
    vector<Movement> moved;
    bool entry = false, imports = false, origins = false, environment = false;
    bool empty() const {
        return added.empty() && removed.empty() && modified.empty() && moved.empty() &&
            !entry && !imports && !origins && !environment;
    }
};
struct PlannedChange { string id, field, before, after; };
class EditPlan {
public:
    uint64_t revision() const { return revision_; }
    const string &target() const { return target_; }
    const string &oldName() const { return old_; }
    const string &newName() const { return next_; }
    const auto &changes() const { return changes_; }
    const auto &blockers() const { return blockers_; }
    const auto &loadedUnits() const { return loaded_; }
    const auto &gaps() const { return gaps_; }
private:
    friend class Project;
    EditPlan(std::shared_ptr<const int> owner, uint64_t revision) : owner_(owner), revision_(revision) {}
    std::weak_ptr<const int> owner_;
    uint64_t revision_;
    string target_, old_, next_;
    vector<PlannedChange> changes_;
    vector<Diagnostic> blockers_;
    vector<ReferenceIssue> gaps_;
    vector<LoadedUnitMap> loaded_;
    vector<std::shared_ptr<const VulOperation>> operations_;
};
} // namespace vulir
