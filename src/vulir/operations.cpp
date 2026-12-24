#include "operations.hpp"
#include "navigation.hpp"

#include <algorithm>
#include <set>
#include <stdexcept>

namespace vulir {
namespace {
using enum ErrorCode;
using Handler = VulOperationHandler;

auto &registry() {
    static std::map<std::type_index, Handler::Factory> factories;
    return factories;
}

OperationResult missing(const string &key) {
    return {failure(IR_NOT_FOUND, "No such element: " + key)};
}

OperationResult outOfRange(const string &path) {
    return {failure(IR_INDEX, "Insertion index exceeds list size", path)};
}

template<class T>
void exchangeItem(vector<T> &items, size_t index, optional<T> &saved) {
    if (saved) {
        items.insert(items.begin() + index, std::move(*saved));
        saved.reset();
    } else {
        saved.emplace(std::move(items.at(index)));
        items.erase(items.begin() + index);
    }
}

// Edits store indices, never references to vector elements. More recent
// edits are always undone before an older command uses its indices again.
struct Site {
    size_t unit;
    struct Step { ChildList list; size_t index; };
    vector<Step> steps;

    template<class D> auto &children(D &doc, ChildList list) const {
        auto *nodes = &doc.units.at(unit).decls;
        for (size_t i = 0; i < steps.size(); ++i) {
            auto &node = nodes->at(steps[i].index);
            const auto next = i + 1 < steps.size() ? steps[i + 1].list : list;
            nodes = next == ChildList::Endpoints ? &node.endpoints :
                    next == ChildList::States ? &node.states : &node.decls;
        }
        return *nodes;
    }
    template<class D> auto &node(D &doc) const {
        auto parent = *this;
        const auto step = parent.steps.back();
        parent.steps.pop_back();
        return parent.children(doc, step.list).at(step.index);
    }

    bool find(const vector<Node> &nodes, ChildList list, const string &id) {
        for (size_t i = 0; i < nodes.size(); ++i) {
            const auto &n = nodes[i];
            steps.push_back({list, i});
            if (n.id == id || find(n.decls, ChildList::Decls, id) ||
                find(n.endpoints, ChildList::Endpoints, id) || find(n.states, ChildList::States, id))
                return true;
            steps.pop_back();
        }
        return false;
    }
};

optional<Site> findSite(const Document &doc, const string &id) {
    for (size_t i = 0; i < doc.units.size(); ++i) {
        Site site{i, {}};
        auto &unit = doc.units[i];
        if (unit.id == id || site.find(unit.decls, ChildList::Decls, id)) return site;
    }
    return {};
}

template<class Map>
void exchangeKey(Map &live, Map &saved, const string &id) {
    auto old = live.extract(id);
    auto next = saved.extract(id);
    if (next) live.insert(std::move(next));
    if (old) saved.insert(std::move(old));
}

template<class Visit>
void subtreeIds(const Node &node, const Visit &visit) {
    visit(node.id);
    for (auto children : {&node.decls, &node.states, &node.endpoints})
        for (const auto &child : *children) subtreeIds(child, visit);
}

// A replacement retains identity-based origins. Removed descendants and
// obsolete compiler offsets travel with the command and return on undo.
struct Metadata {
    string unit;
    bool whole_unit = false;
    std::set<string> removed;
    std::set<string> changed;
    std::map<string, vector<Origin>> origins;
    Environment saved;
    SourceInfo positions;

    explicit Metadata(string unit) : unit(std::move(unit)) {}
    void collect(const Node &node, bool before) {
        subtreeIds(node, [&](const string &id) {
            if (before) {
                changed.insert(id);
                removed.insert(id);
            } else removed.erase(id);
        });
    }
    void exchange(Design &design) {
        for (const auto &id : removed) exchangeKey(design.document.origins, origins, id);
        auto &env = design.environment;
        if (whole_unit) {
            exchangeKey(env.sources, saved.sources, unit);
            if (removed.contains(unit)) exchangeKey(env.simulation_headers, saved.simulation_headers, unit);
        } else if (auto it = env.sources.find(unit); it != env.sources.end()) {
            for (const auto &id : changed) {
                exchangeKey(it->second.declarations, positions.declarations, id);
                exchangeKey(it->second.code, positions.code, id);
            }
        }
    }
};

class AddUnitHandler final : public OperationHandler<AddUnit> {
    OperationResult plan(const Design &d, const AddUnit &op) override {
        const auto size = d.document.units.size();
        const auto index = op.index == append ? size : op.index;
        if (index > size) return outOfRange("/units");
        vector<string> keys;
        if (!op.origins.empty()) {
            std::set<string> ids{op.unit.id};
            for (const auto &node : op.unit.decls)
                subtreeIds(node, [&](const string &id) { ids.insert(id); });
            for (const auto &[key, _] : op.origins) {
                if (!ids.contains(key))
                    return {failure(IR_ORIGIN, "Origin outside the added unit: " + key, "/origins")};
                keys.push_back(key);
            }
        }
        reversible([index, item = optional<Unit>(op.unit), keys = std::move(keys),
                    origins = op.origins](Design &design) mutable {
            exchangeItem(design.document.units, index, item);
            for (const auto &key : keys) exchangeKey(design.document.origins, origins, key);
        });
        return {};
    }
};
RegisterOperation<AddUnit, AddUnitHandler> addUnit;

class AddNodeHandler final : public OperationHandler<AddNode> {
    OperationResult plan(const Design &d, const AddNode &op) override {
        auto site = findSite(d.document, op.parent_id);
        if (!site) return missing(op.parent_id);
        const auto list = op.list;
        if ((site->steps.empty() && list != ChildList::Decls) ||
            (list != ChildList::Decls && list != ChildList::States && list != ChildList::Endpoints))
            return {failure(IR_SCHEMA, "Invalid child list for parent", locate(d.document, op.parent_id).path)};
        const auto size = site->children(d.document, list).size();
        const auto index = op.index == append ? size : op.index;
        if (index > size) return outOfRange(locate(d.document, op.parent_id).path);
        this->reversible([parent = *site, list, index, item = optional<Node>(op.node)](Design &design) mutable {
            exchangeItem(parent.children(design.document, list), index, item);
        });
        return {};
    }
};
RegisterOperation<AddNode, AddNodeHandler> addNode;

template<class Op> class UnitHandler final : public OperationHandler<Op> {
    OperationResult plan(const Design &d, const Op &op) override {
        const string &id = [&]() -> const string & {
            if constexpr (std::is_same_v<Op, UpdateUnit>) return op.value.id;
            else return op.value;
        }();
        const auto site = findSite(d.document, id);
        if (!site || !site->steps.empty()) return missing(id);
        const size_t index = site->unit;
        const Unit &old = d.document.units.at(index);
        if constexpr (std::is_same_v<Op, GetUnit>) return {{}, old};
        Metadata metadata(id);
        metadata.whole_unit = true;
        for (const auto &node : old.decls) metadata.collect(node, true);
        if constexpr (std::is_same_v<Op, UpdateUnit>) {
            for (const auto &node : op.value.decls) metadata.collect(node, false);
            this->reversible([index, item = op.value, metadata = std::move(metadata)](Design &design) mutable {
                std::swap(design.document.units.at(index), item);
                metadata.exchange(design);
            });
        } else {
            metadata.removed.insert(id);
            this->reversible([index, item = optional<Unit>{}, metadata = std::move(metadata)](Design &design) mutable {
                exchangeItem(design.document.units, index, item);
                metadata.exchange(design);
            });
        }
        return {};
    }
};
RegisterOperation<GetUnit, UnitHandler<GetUnit>> getUnit;
RegisterOperation<RemoveUnit, UnitHandler<RemoveUnit>> removeUnit;
RegisterOperation<UpdateUnit, UnitHandler<UpdateUnit>> updateUnit;

template<class Op> class NodeHandler final : public OperationHandler<Op> {
    OperationResult plan(const Design &d, const Op &op) override {
        const string &id = [&]() -> const string & {
            if constexpr (std::is_same_v<Op, UpdateNode>) return op.value.id;
            else return op.value;
        }();
        auto site = findSite(d.document, id);
        if (!site || site->steps.empty()) return missing(id);
        const auto &old = site->node(d.document);
        if constexpr (std::is_same_v<Op, GetNode>) return {{}, old};
        Metadata metadata(d.document.units[site->unit].id);
        metadata.collect(old, true);
        if constexpr (std::is_same_v<Op, UpdateNode>) {
            metadata.collect(op.value, false);
            this->reversible([site = *site, item = op.value, metadata = std::move(metadata)](Design &design) mutable {
                std::swap(site.node(design.document), item);
                metadata.exchange(design);
            });
        } else {
            const auto step = site->steps.back();
            site->steps.pop_back();
            this->reversible([parent = *site, step, item = optional<Node>{},
                        metadata = std::move(metadata)](Design &design) mutable {
                exchangeItem(parent.children(design.document, step.list), step.index, item);
                metadata.exchange(design);
            });
        }
        return {};
    }
};
RegisterOperation<GetNode, NodeHandler<GetNode>> getNode;
RegisterOperation<RemoveNode, NodeHandler<RemoveNode>> removeNode;
RegisterOperation<UpdateNode, NodeHandler<UpdateNode>> updateNode;

template<class Op> class ImportHandler final : public OperationHandler<Op> {
    OperationResult plan(const Design &d, const Op &op) override {
        const auto &items = d.document.imports;
        if constexpr (std::is_same_v<Op, AddImport>) {
            this->reversible([i = items.size(), item = optional<Import>(op.value)](Design &design) mutable {
                exchangeItem(design.document.imports, i, item);
            });
        } else {
            const string &key = [&]() -> const string & {
                if constexpr (std::is_same_v<Op, UpdateImport>) return op.value.slot;
                else return op.value;
            }();
            auto it = std::ranges::find(items, key, &Import::slot);
            if (it == items.end()) return missing(key);
            const size_t index = it - items.begin();
            if constexpr (std::is_same_v<Op, GetImport>) return {{}, *it};
            else if constexpr (std::is_same_v<Op, UpdateImport>) {
                const bool unbind = it->kind == "asset" && op.value.kind != "asset";
                this->reversible([index, item = op.value, unbind, saved = Environment{}](Design &design) mutable {
                    std::swap(design.document.imports.at(index), item);
                    if (unbind) {
                        exchangeKey(design.environment.assets, saved.assets, item.slot);
                        exchangeKey(design.environment.discover, saved.discover, item.slot);
                    }
                });
            } else {
                this->reversible([index, item = optional<Import>{}, key, saved = Environment{}](Design &design) mutable {
                    exchangeItem(design.document.imports, index, item);
                    exchangeKey(design.environment.assets, saved.assets, key);
                    exchangeKey(design.environment.discover, saved.discover, key);
                });
            }
        }
        return {};
    }
};
RegisterOperation<AddImport, ImportHandler<AddImport>> addImport;
RegisterOperation<GetImport, ImportHandler<GetImport>> getImport;
RegisterOperation<UpdateImport, ImportHandler<UpdateImport>> updateImport;
RegisterOperation<RemoveImport, ImportHandler<RemoveImport>> removeImport;

class GetOriginsHandler final : public OperationHandler<GetOrigins> {
    OperationResult plan(const Design &d, const GetOrigins &op) override {
        auto it = d.document.origins.find(op.value);
        if (it == d.document.origins.end()) return missing(op.value);
        return {{}, it->second};
    }
};
RegisterOperation<GetOrigins, GetOriginsHandler> getOrigins;

class SetOriginsHandler final : public OperationHandler<SetOrigins> {
    OperationResult plan(const Design &d, const SetOrigins &op) override {
        if (!findSite(d.document, op.id)) return missing(op.id);
        std::map<string, vector<Origin>> saved;
        if (!op.origins.empty()) saved.emplace(op.id, op.origins);
        this->reversible([id = op.id, saved = std::move(saved)](Design &design) mutable {
            exchangeKey(design.document.origins, saved, id);
        });
        return {};
    }
};
RegisterOperation<SetOrigins, SetOriginsHandler> setOrigins;

class SelectTopHandler final : public OperationHandler<SelectTop> {
    OperationResult plan(const Design &d, const SelectTop &op) override {
        bool top = false, harness = !op.entry.harness;
        for (const auto &unit : d.document.units) {
            top |= unit.kind == "module" && unit.name == op.entry.top;
            harness |= unit.kind == "harness" && unit.id == op.entry.harness;
        }
        if (!top) return {failure(IR_ENTRY, "Unknown top module " + op.entry.top, "/entry/top")};
        if (!harness) return {failure(IR_ENTRY, "Unknown harness " + *op.entry.harness, "/entry/harness")};
        this->reversible([entry = optional<Entry>(op.entry)](Design &design) mutable {
            std::swap(design.document.entry, entry);
        });
        return {};
    }
};
RegisterOperation<SelectTop, SelectTopHandler> selectTop;

class ClearEntryHandler final : public OperationHandler<ClearEntry> {
    OperationResult plan(const Design &, const ClearEntry &) override {
        this->reversible([entry = optional<Entry>{}](Design &design) mutable {
            std::swap(design.document.entry, entry);
        });
        return {};
    }
};
RegisterOperation<ClearEntry, ClearEntryHandler> clearEntry;

class GetEntryHandler final : public OperationHandler<GetEntry> {
    OperationResult plan(const Design &d, const GetEntry &) override {
        if (!d.document.entry) return missing("entry");
        return {{}, *d.document.entry};
    }
};
RegisterOperation<GetEntry, GetEntryHandler> getEntry;

class GetDesignHandler final : public OperationHandler<GetDesign> {
    OperationResult plan(const Design &d, const GetDesign &) override { return {{}, d}; }
};
RegisterOperation<GetDesign, GetDesignHandler> getDesign;

class GetEnvironmentHandler final : public OperationHandler<GetEnvironment> {
    OperationResult plan(const Design &d, const GetEnvironment &) override { return {{}, d.environment}; }
};
RegisterOperation<GetEnvironment, GetEnvironmentHandler> getEnvironment;

class ReplaceDesignHandler final : public OperationHandler<ReplaceDesign> {
    OperationResult plan(const Design &, const ReplaceDesign &op) override {
        this->reversible([other = op.value](Design &design) mutable { std::swap(design, other); });
        return {};
    }
};
RegisterOperation<ReplaceDesign, ReplaceDesignHandler> replaceDesign;

class SetEnvironmentHandler final : public OperationHandler<SetEnvironment> {
    OperationResult plan(const Design &, const SetEnvironment &op) override {
        this->reversible([other = op.value](Design &design) mutable { std::swap(design.environment, other); });
        return {};
    }
};
RegisterOperation<SetEnvironment, SetEnvironmentHandler> setEnvironment;
} // namespace

bool VulOperationHandler::registerHandler(std::type_index type, Factory factory) {
    if (!factory || !registry().emplace(type, factory).second)
        throw std::logic_error("Invalid or duplicate VULIR operation registration");
    return true;
}

OperationResult Project::execute(const VulOperation &op) {
    return change({&op}, false);
}

Diagnostic Project::applyBatch(uint64_t base, const vector<const VulOperation *> &operations) {
    if (base != revision_) return failure(IR_BIND, "Stale project revision");
    if (operations.empty()) return {};
    return change(operations, true).status;
}

OperationResult Project::change(const vector<const VulOperation *> &operations, bool batch) {
    Edit edit{{}, provider_, provider_};
    optional<Design> working;
    OperationResult result;
    try {
        for (const auto *op : operations) {
            if (!op) return {failure(IR_UNSUPPORTED, "Null operation")};
            auto it = registry().find(typeid(*op));
            if (it == registry().end()) return {failure(IR_UNSUPPORTED, "Unregistered VULIR operation")};
            auto handler = it->second();
            if (!handler) return {failure(IR_INTERNAL, "Missing VULIR operation handler")};
            result = handler->prepare(working ? *working : design_, *op);
            if (!result.ok()) return result;
            if (!handler->changesDesign()) {
                if (batch) return {failure(IR_UNSUPPORTED, "Batch requires write operations")};
                return result;
            }
            if (!working) working.emplace(design_);
            handler->forward(*working);
            edit.handlers.push_back(std::move(handler));
            if (dynamic_cast<const ReplaceDesign *>(op)) edit.after = {};
        }
        ++checks_;
        if (auto diagnostic = vulir::checkFormat(working->document); !diagnostic.ok())
            return {std::move(diagnostic)};
        auto next = edit.after ? edit.after() : UnitLookup{};
        auto provider = edit.after;
        undo_.push_back(std::move(edit));
        design_ = std::move(*working);
        provider_ = std::move(provider);
        lookup_ = std::move(next);
        ++generation_;
        ++revision_;
        redo_.clear();
        return result;
    } catch (const std::exception &error) {
        return {diagnose(document(), error)};
    }
}

Diagnostic Project::undo() {
    if (undo_.empty()) return failure(IR_NOT_FOUND, "Nothing to undo");
    auto &edit = undo_.back();
    for (auto it = edit.handlers.rbegin(); it != edit.handlers.rend(); ++it) (*it)->reverse(design_);
    provider_ = edit.before;
    refresh();
    ++revision_;
    redo_.push_back(std::move(edit));
    undo_.pop_back();
    return {};
}

Diagnostic Project::redo() {
    if (redo_.empty()) return failure(IR_NOT_FOUND, "Nothing to redo");
    auto &edit = redo_.back();
    for (auto &handler : edit.handlers) handler->forward(design_);
    provider_ = edit.after;
    refresh();
    ++revision_;
    undo_.push_back(std::move(edit));
    redo_.pop_back();
    return {};
}
} // namespace vulir
