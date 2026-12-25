#pragma once

#include "edit_plan.hpp"
#include "validate.hpp"
#include <limits>
#include <memory>
#include <typeindex>
#include <type_traits>
#include <variant>

namespace vulir {
namespace editing { struct QueryCache; }
struct EditorStats {
    uint64_t positionBuilds = 0, graphBuilds = 0, workingCopies = 0;
};

struct AddUnit final : VulOperation {
    Unit unit;
    size_t index;
    std::map<string, vector<Origin>> origins; // optional source records for the new subtree
    explicit AddUnit(Unit unit, size_t index = append) : unit(std::move(unit)), index(index) {}
};

struct AddNode final : VulOperation {
    string parent_id;
    Node node;
    ChildList list;
    size_t index;
    AddNode(string parent_id, Node node, ChildList list = ChildList::Decls, size_t index = append)
        : parent_id(std::move(parent_id)), node(std::move(node)), list(list), index(index) {}
};

using UpdateUnit = Command<struct UpdateUnitTag, Unit>;
using UpdateNode = Command<struct UpdateNodeTag, Node>;
using GetUnit = Command<struct GetUnitTag, string>;
using GetNode = Command<struct GetNodeTag, string>;
using RemoveUnit = Command<struct RemoveUnitTag, string>;
using RemoveNode = Command<struct RemoveNodeTag, string>;
using AddImport = Command<struct AddImportTag, Import>;
using GetImport = Command<struct GetImportTag, string>;
using UpdateImport = Command<struct UpdateImportTag, Import>;
using RemoveImport = Command<struct RemoveImportTag, string>;
using GetOrigins = Command<struct GetOriginsTag, string>;
using ReplaceDesign = Command<struct ReplaceDesignTag, Design>;
using SetEnvironment = Command<struct SetEnvironmentTag, Environment>;

struct SetOrigins final : VulOperation {
    string id;
    vector<Origin> origins; // empty removes the mapping
    SetOrigins(string id, vector<Origin> origins) : id(std::move(id)), origins(std::move(origins)) {}
};

struct SelectTop final : VulOperation {
    Entry entry;
    explicit SelectTop(string top, optional<string> harness = {})
        : entry{std::move(top), std::move(harness)} {}
};
struct ClearEntry final : VulOperation {};
struct GetEntry final : VulOperation {};
struct GetDesign final : VulOperation {};
struct GetEnvironment final : VulOperation {};

using QueryValue = std::variant<std::monostate, Unit, Node, Import, Entry, vector<Origin>, Design, Environment,
                                Rows, NodeLocation, Statistics, IdMap, References, vector<Node>, vector<Binding>>;
struct OperationResult {
    Diagnostic status;
    QueryValue value;
    uint64_t revision = 0;
    bool ok() const noexcept { return status.ok(); }
    template<class T> const T &get() const & { return std::get<T>(value); }
    template<class T> T get() && { return std::get<T>(std::move(value)); }
};

struct BatchResult {
    Diagnostic status;
    uint64_t baseRevision = 0, revision = 0;
    FailureStage stage = FailureStage::None;
    optional<size_t> opIndex;
    string target, field;
    vector<OperationResult> results;
    ChangeSet changes;
    bool ok() const { return status.ok(); }
};

// A handler plans a reversible change against a const view. Planning cannot
// mutate a project. Queries return a value without installing a change.
class VulOperationHandler {
    friend class Project;
    editing::QueryCache *queries_ = nullptr;
protected:
    editing::QueryCache *queries() const { return queries_; }
public:
    virtual ~VulOperationHandler() = default;
    virtual OperationResult prepare(const Design &, const VulOperation &) = 0;
    bool changesDesign() const { return bool(forward_); }
    void forward(Design &design) { if (forward_) forward_(design); }
    void reverse(Design &design) {
        if (reverse_) reverse_(design);
        else forward(design);
    }

    using Factory = std::unique_ptr<VulOperationHandler>(*)();
    static bool registerHandler(std::type_index, Factory);

protected:
    // Supply both actions, or a single exchange that is its own inverse.
    // Perform fallible checks in prepare(). Actions must own their data,
    // never capture references to the command or elements of the project.
    using Action = std::function<void(Design &)>;
    void reversible(Action forward, Action reverse = {}) {
        forward_ = std::move(forward);
        reverse_ = std::move(reverse);
    }
private:
    Action forward_, reverse_;
};

template<class Op> class OperationHandler : public VulOperationHandler {
    OperationResult prepare(const Design &design, const VulOperation &op) final {
        return plan(design, dynamic_cast<const Op &>(op));
    }
protected:
    virtual OperationResult plan(const Design &, const Op &) = 0;
};

template<class Op, class Handler> struct RegisterOperation {
    static_assert(std::is_base_of_v<VulOperation, Op>);
    static_assert(std::is_base_of_v<VulOperationHandler, Handler>);
    RegisterOperation() {
        VulOperationHandler::registerHandler(typeid(Op), []() -> std::unique_ptr<VulOperationHandler> {
            return std::make_unique<Handler>();
        });
    }
};


// Editable is the invariant maintained by execute/undo/redo. Stronger
// guarantees belong to a particular evaluation, never to the document.
enum class ProjectState { Editable, Valid, Buildable };
struct ProjectStatus;
struct BuildOptions;
struct GeneratedFiles;
struct Analysis;

struct Revision {
    uint64_t number, generation;
    Design design;
    UnitLookup lookup;
};
using LookupFactory = std::function<UnitLookup()>;

class Project {
public:
    Project() = default;
    Project(Project &&) noexcept = default;
    Project &operator=(Project &&) noexcept = default;
    Project(const Project &) = delete;
    Project &operator=(const Project &) = delete;

    const Document &document() const { return design_.document; }
    const Design &design() const { return design_; }
    ReadResult<vector<Node>> readNodes(const vector<string> &ids) const;
    ReadResult<StrictRows> projectFieldsStrict(const vector<string> &ids, const vector<string> &keys) const;
    OperationResult execute(const VulOperation &);
    Diagnostic applyBatch(uint64_t baseRevision, const vector<const VulOperation *> &);
    Diagnostic applyBatch(uint64_t baseRevision, const vector<const VulOperation *> &,
                          vector<OperationResult> &results);
    BatchResult applyBatchDetailed(uint64_t base, const vector<const VulOperation *> &);
    EditPlan planLoadUnits(const vector<string> &names) const;
    EditPlan planRename(const string &id, const string &newName) const;
    BatchResult commit(const EditPlan &, Coverage = Coverage::Complete);
    BatchResult undoDetailed();
    BatchResult redoDetailed();
    uint64_t revision() const { return revision_; }
    EditorStats editorStats() const { return stats_; }
    uint64_t formatChecks() const { return checks_; }
    Revision readRevision() const { return {revision_, generation_, design_, freshLookup()}; }
    Diagnostic undo();
    Diagnostic redo();
    bool canUndo() const { return !undo_.empty(); }
    bool canRedo() const { return !redo_.empty(); }
    void clearHistory() { undo_.clear(); redo_.clear(); }

    // The lookup is a build dependency, outside the editable document.
    void setLookup(UnitLookup lookup) {
        setProvider(lookup ? LookupFactory([lookup = std::move(lookup)] { return lookup; }) : LookupFactory{});
    }
    void setProvider(LookupFactory provider);
    Diagnostic trySetProvider(const LookupFactory &provider);
    Diagnostic trySetProvider(LookupFactory &&provider);
    const UnitLookup &lookup() const { return lookup_; }

    DiagnosticList checkAll(CheckLevel level, size_t limit) const { return vulir::checkAll(document(),level,limit); }
    Diagnostic checkFormat() const { return vulir::checkFormat(document()); }
    Diagnostic checkSyntax() const { return vulir::checkSyntax(document()); }
    Diagnostic check(CheckLevel level = CheckLevel::Syntax) const;
    Diagnostic check(CheckLevel, const BuildOptions &) const;
    ProjectStatus assess(ProjectState) const;
    ProjectStatus assess(ProjectState, const BuildOptions &) const;
    Analysis analyze() const;
    Analysis analyze(const BuildOptions &) const;
    GeneratedFiles simgen() const;
    GeneratedFiles simgen(const BuildOptions &) const;
    GeneratedFiles rtlgen() const;
    GeneratedFiles rtlgen(const BuildOptions &) const;
private:
    mutable EditorStats stats_;
    mutable std::shared_ptr<editing::QueryCache> queries_;
    editing::QueryCache &queryCache() const;
    Design design_;
    UnitLookup lookup_;
    LookupFactory provider_;
    UnitLookup freshLookup() const { return provider_ ? provider_() : UnitLookup{}; }
    void installProvider(LookupFactory &, UnitLookup &) noexcept;
    std::shared_ptr<const int> identity_ = std::make_shared<const int>(0);
    Diagnostic moveHistory(bool undo, ChangeSet *changes = nullptr);
    BatchResult historyDetailed(bool undo);
    uint64_t revision_ = 0, generation_ = 0, checks_ = 0;
    struct Edit {
        vector<std::unique_ptr<VulOperationHandler>> handlers;
        // Only a whole-design replacement crosses a provider boundary.
        bool replacesDesign = false;
        LookupFactory otherProvider;
        ChangeSet changes;
    };
    OperationResult change(const vector<const VulOperation *> &, bool batch, vector<OperationResult> *results = nullptr,
                           BatchResult *detail = nullptr);
    using History = vector<Edit>;
    History undo_, redo_;
};
} // namespace vulir
