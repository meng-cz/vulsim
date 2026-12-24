#pragma once

#include "input.hpp"
#include "validate.hpp"
#include <limits>
#include <memory>
#include <typeindex>
#include <type_traits>
#include <variant>

namespace vulir {

// Commands are values. A fresh handler belongs to one execution in one project.
struct VulOperation {
    virtual ~VulOperation() = default;
};

enum class ChildList { Decls, Endpoints, States };
inline constexpr size_t append = std::numeric_limits<size_t>::max();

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

// The tag gives each command its own dispatch identity, even for identical payloads.
template<class Tag, class T> struct Command final : VulOperation {
    T value;
    explicit Command(T value) : value(std::move(value)) {}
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

using QueryValue = std::variant<std::monostate, Unit, Node, Import, Entry, vector<Origin>, Design, Environment>;
struct OperationResult {
    Diagnostic status;
    QueryValue value;
    bool ok() const noexcept { return status.ok(); }
    template<class T> const T &get() const & { return std::get<T>(value); }
    template<class T> T get() && { return std::get<T>(std::move(value)); }
};

// A handler plans a reversible change against a const view. Planning cannot
// mutate a project. Queries return a value without installing a change.
class VulOperationHandler {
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

enum class CheckLevel { Format, Syntax, Semantics, Synthesizability };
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
    OperationResult execute(const VulOperation &);
    Diagnostic applyBatch(uint64_t baseRevision, const vector<const VulOperation *> &);
    uint64_t revision() const { return revision_; }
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
    void setProvider(LookupFactory provider) {
        provider_ = std::move(provider);
        refresh();
        ++revision_;
        redo_.clear();
    }
    const UnitLookup &lookup() const { return lookup_; }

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
    Design design_;
    UnitLookup lookup_;
    LookupFactory provider_;
    UnitLookup freshLookup() const { return provider_ ? provider_() : UnitLookup{}; }
    void refresh() { lookup_ = freshLookup(); ++generation_; }
    uint64_t revision_ = 0, generation_ = 0, checks_ = 0;
    struct Edit {
        vector<std::unique_ptr<VulOperationHandler>> handlers;
        LookupFactory before, after;
    };
    OperationResult change(const vector<const VulOperation *> &, bool batch);
    using History = vector<Edit>;
    History undo_, redo_;
};
} // namespace vulir
