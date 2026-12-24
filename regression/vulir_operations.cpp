// Model-only project editing. No source reader, filesystem or Core required.
#include "vulir/operations.hpp"
#include "vulir/validate.hpp"

#include <source_location>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace {
using namespace vulir;
using enum ErrorCode;

void check(bool ok, const string &message) {
    if (!ok) throw std::runtime_error("VULIR operations: " + message);
}

void expect(const Diagnostic &d, ErrorCode code = OK,
            std::source_location at = std::source_location::current()) {
    if (d.code != code || d.ok() != (code == OK))
        throw std::runtime_error("VULIR operations line " + std::to_string(at.line()) + ": expected " +
                                 errorName(code) + ", got " + d.name() + " " + d.path + " " + d.message);
}

template<class Command>
auto run(Project &p, Command cmd, ErrorCode code = OK,
         std::source_location at = std::source_location::current()) {
    auto result = p.execute(std::move(cmd));
    expect(result.status, code, at);
    check(result.ok() == result.status.ok(), "result and diagnostic disagree");
    return result;
}

void history() {
    Project p, other;
    check(!p.canUndo() && !p.canRedo() && !p.undo().ok() && !p.redo().ok(), "empty history");
    run(p, AddUnit{{"module", "top", "Top"}});
    run(other, AddUnit{{"module", "top", "Other"}});
    run(p, AddUnit{{"header", "first"}, 0});
    run(p, UpdateUnit{{"module", "top", "Renamed"}});
    check(p.design().document.units.at(1).name == "Renamed", "unit replacement changed order");
    expect(p.undo());
    check(run(p, GetUnit{"top"}).get<Unit>().name == "Top", "undo unit replacement");
    check(run(other, GetUnit{"top"}).get<Unit>().name == "Other", "projects share an ID namespace");

    // Invalid mutations and all queries must leave both histories intact.
    run(p, GetUnit{"missing"}, IR_NOT_FOUND);
    run(p, UpdateUnit{{"header", "missing"}}, IR_NOT_FOUND);
    run(p, AddUnit{{"header", "top"}}, IR_ID);
    run(p, AddUnit{{"header", "_bad"}}, IR_ID);
    run(p, AddUnit{{"header", "last"}, 3}, IR_INDEX);
    run(p, AddNode{"missing", {"interface", "api"}}, IR_NOT_FOUND);
    run(p, AddNode{"top", {"interface", "api"}, ChildList::Decls, 1}, IR_INDEX);
    run(p, AddNode{"top", {"unknown", "bad"}}, IR_SCHEMA);
    check(p.canUndo() && p.canRedo() && p.document().units.size() == 2 &&
          p.document().units.at(1).decls.empty(), "failed command mutated project");
    expect(p.redo());
    check(run(p, GetUnit{"top"}).get<Unit>().name == "Renamed", "query lost redo");
    expect(p.undo());
    run(p, RemoveUnit{"first"});
    check(!p.canRedo() && !p.redo().ok(), "new edit retained old branch");
    expect(p.undo());
    check(p.document().units.at(0).id == "first", "undo lost insertion position");
    p.clearHistory();
    check(!p.canUndo() && !p.canRedo() && p.document().units.at(1).name == "Top", "clear history");
    expect(other.undo());
    check(other.document().units.empty() && p.document().units.size() == 2, "undo affected another project");
}

void subtrees() {
    Project p;
    run(p, AddUnit{{"module", "top", "Top", {{"when", "left", {{"expr", "false"}}},
                                              {"when", "right", {{"expr", "true"}}}}}});
    run(p, AddNode{"top", {"staged_pipeline", "pipe", {{"name", "p"}}}, ChildList::Decls, 1});
    expect(checkSyntax(p.document()), IR_STAGE);
    Node stage{"stage", "stage1", {{"name", "calc"}}};
    stage.body = Code{"// stage body"};
    run(p, AddNode{"pipe", stage});
    run(p, AddNode{"pipe", {"ireg", "input", {{"name", "x"}, {"type", "T"}}}, ChildList::Endpoints});
    run(p, AddNode{"stage1", {"state", "b", {{"name", "b"}, {"type", "T"}}}, ChildList::States});
    run(p, AddNode{"stage1", {"state", "a", {{"name", "a"}, {"type", "T"}}}, ChildList::States, 0});
    expect(checkSyntax(p.document()));
    const Origin text{"text", "buffer:top", {1, 0}, {1, 7}};
    const Origin graph{"graph", "graph:top", {}, {}, "node1", "/type"};
    run(p, SetOrigins{"top", {text}});
    run(p, SetOrigins{"input", {text}});
    run(p, SetOrigins{"a", {text, graph}});
    run(p, SetOrigins{"a", {{"text", "buffer:top", {-1, 0}, {1, 7}}}}, IR_ORIGIN);
    run(p, SetOrigins{"a", {}});
    check(!p.document().origins.contains("a"), "clear origins");
    expect(p.undo());
    Environment env;
    env.sources["top"].declarations["input"] = {4, 2};
    env.sources["top"].code["stage1"] = {{5, 3}};
    env.simulation_headers["top"] = {"adapter.hpp"};
    run(p, SetEnvironment{env});
    run(p, UpdateNode{{"ireg", "input", {{"name", "y"}, {"type", "T"}}}});
    check(run(p, GetNode{"pipe"}).get<Node>().endpoints.at(0).attrs.at("name") == "y", "edit endpoint");
    check(!p.design().environment.sources.at("top").declarations.contains("input") &&
          p.document().origins.contains("input"), "edit retained stale offsets or lost origin");
    expect(p.undo());
    run(p, RemoveNode{"a"});
    check(run(p, GetNode{"stage1"}).get<Node>().states.at(0).id == "b", "remove nested state");
    expect(p.undo());
    p.clearHistory();

    run(p, RemoveNode{"pipe"});
    check(p.document().origins.size() == 1 && p.document().origins.contains("top") &&
          p.design().environment.sources.at("top").code.empty() &&
          p.document().units.at(0).decls.at(1).id == "right", "subtree removal");
    run(p, GetNode{"a"}, IR_NOT_FOUND);
    expect(p.undo());
    const auto pipe = run(p, GetNode{"pipe"}).get<Node>();
    check(p.document().units.at(0).decls.at(1).id == "pipe" && pipe.endpoints.at(0).id == "input" &&
          pipe.decls.at(0).body.value().text == stage.body->text && pipe.decls[0].states.at(0).id == "a" &&
          pipe.decls[0].states.at(1).id == "b", "undo did not restore ordered tree");
    const auto origins = run(p, GetOrigins{"a"}).get<vector<Origin>>();
    check(origins.at(0).end.column == 7 && origins.at(1).field == "/type", "source order or position");
    auto duplicate = pipe;
    duplicate.decls[0].states[0].id = "input";
    run(p, UpdateNode{duplicate}, IR_ID);
    check(!p.canUndo() && p.canRedo() && p.document().origins.size() == 3 &&
          run(p, GetNode{"a"}).get<Node>().id == "a", "partial replacement or extra history record");
    expect(p.redo());
    run(p, GetNode{"input"}, IR_NOT_FOUND);
    expect(p.undo());

    run(p, UpdateNode{{"when", "pipe", {{"expr", "false"}}}});
    check(p.document().origins.size() == 1, "replacement left stale descendant origins");
    expect(p.undo());
    run(p, RemoveUnit{"top"});
    check(p.document().origins.empty() && p.design().environment.sources.empty() &&
          p.design().environment.simulation_headers.empty(), "unit removal left stale metadata");
    expect(p.undo());
    const auto &source = p.design().environment.sources.at("top");
    check(p.document().origins.size() == 3 && source.declarations.at("input").column == 2 &&
          source.code.at("stage1").at(0).line == 5 &&
          p.design().environment.simulation_headers.at("top").at(0) == "adapter.hpp", "restore metadata");
    expect(checkSyntax(p.document()));
}

void references() {
    Project p;
    Node simulation{"simulation", "run"};
    simulation.body = Code{};
    run(p, AddUnit{{"harness", "main", "", {simulation}}});
    run(p, AddUnit{{"module", "top", "Top"}});
    run(p, SelectTop{"missing"}, IR_ENTRY);
    run(p, SelectTop{"Top", "top"}, IR_ENTRY);
    run(p, SelectTop{"Top", "main"});
    expect(checkSyntax(p.document()));
    const auto selection = run(p, GetEntry{});
    run(p, ClearEntry{});
    check(!p.document().entry, "clear entry");
    run(p, GetEntry{}, IR_NOT_FOUND);
    check(selection.get<Entry>().harness == "main", "query result was not a snapshot");
    expect(p.undo());
    check(p.document().entry.value().harness == "main", "restore harness selection");
    run(p, SelectTop{"Top"});
    check(p.document().entry->top == "Top" && !p.document().entry->harness, "top-only selection");

    run(p, AddImport{{"asset", "data"}});
    run(p, AddImport{{"library", "data"}}, IR_IMPORT);
    run(p, AddNode{"top", {"rom", "data", {{"name", "rom"}, {"size", "4"},
                                            {"data_width", "8"}, {"init", "data"}}}});
    expect(checkSyntax(p.document()));
    run(p, UpdateImport{{"library", "data"}});
    expect(checkSyntax(p.document()), IR_IMPORT);
    expect(p.undo());
    check(run(p, GetImport{"data"}).get<Import>().kind == "asset", "undo import");
    expect(p.redo());
    check(run(p, GetImport{"data"}).get<Import>().kind == "library", "redo import");
    expect(p.undo());
    Environment env;
    env.assets["data"] = "rom.dat";
    run(p, SetEnvironment{env});
    run(p, UpdateImport{{"library", "data"}});
    check(p.design().environment.assets.empty(), "stale asset after changing import kind");
    expect(p.undo());
    check(p.design().environment.assets.at("data") == "rom.dat", "restore changed import binding");
    run(p, RemoveImport{"data"});
    run(p, GetImport{"data"}, IR_NOT_FOUND);
    check(p.design().environment.assets.empty(), "stale asset after removal");
    expect(p.undo());
    check(run(p, GetImport{"data"}).get<Import>().kind == "asset" &&
          p.design().environment.assets.at("data") == "rom.dat", "restore removed import");
}

void unitOrigins() {
    Project p;
    Design d;
    d.environment.sources["m"].declarations["gate"] = {3, 1};
    d.document.origins["gate"] = {{"text", "gate.vul"}};
    run(p, ReplaceDesign{d});
    AddUnit add{{"module", "m", "Top", {{"when", "gate", {{"expr", "false"}}}}}};
    add.origins["outside"] = {{"text", "outside.vul"}};
    run(p, add, IR_ORIGIN);
    add.origins.clear();
    add.origins["m"] = {{"text", "top.vul"}};
    run(p, add);
    check(p.design().environment.sources.at("m").declarations.at("gate").line == 3 &&
          p.document().origins.at("gate").at(0).uri == "gate.vul", "add erased preloaded metadata");
    expect(p.undo());
    check(!p.document().origins.contains("m") && p.document().origins.contains("gate"), "undo add origins");
    expect(p.redo());
    check(p.document().origins.at("m").at(0).uri == "top.vul", "redo add origins");
}

void partialEdits() {
    Project p;
    run(p, AddUnit{{"module", "top", "Top", {{"interface", "api"}}}});
    run(p, AddNode{"top", {"use_version", "use", {{"name", "A"}}}});
    expect(checkSyntax(p.document()), IR_VERSION);
    run(p, AddNode{"top", {"version", "v", {{"name", "A"}}}});
    run(p, AddNode{"v", {"when", "off", {{"expr", "false"}}}});
    expect(checkSyntax(p.document()));
    run(p, AddNode{"off", {"request", "port", {{"name", "q"}}}});
    expect(p.checkFormat());
    const auto error = p.checkSyntax();
    expect(error, IR_SCOPE);
    check(error.unit_id == "top" && error.node_id == "port" &&
          error.path == "/units/0/decls/2/decls/0/decls/0", "diagnostic in a disabled branch");
    expect(p.undo());
    expect(checkSyntax(p.document()));
    expect(p.redo());
    expect(checkSyntax(p.document()), IR_SCOPE);
}

// An extension only needs an operation and a registered handler. Project
// supplies the format check, rollback and history for it as for built-ins.
using RenameFirst = Command<struct RenameFirstTag, string>;
struct RenameHandler final : OperationHandler<RenameFirst> {
    OperationResult plan(const Design &design, const RenameFirst &op) override {
        if (design.document.units.empty()) return {failure(IR_NOT_FOUND, "No unit")};
        reversible([name = op.value](Design &d) { d.document.units.front().name = name; },
                   [name = design.document.units.front().name](Design &d) { d.document.units.front().name = name; });
        return {};
    }
};
const RegisterOperation<RenameFirst, RenameHandler> registerRename;

void extensions() {
    Project p;
    Design d;
    d.document.units.push_back({"module", "id", "First"});
    d.environment.project_dir = "before";
    run(p, ReplaceDesign{d});
    const auto snapshot = run(p, GetDesign{});
    d.environment.project_dir = "after";
    run(p, SetEnvironment{d.environment});
    check(run(p, GetEnvironment{}).get<Environment>().project_dir == "after" &&
          snapshot.get<Design>().environment.project_dir == "before", "set environment");
    run(p, RenameFirst{"Second"});
    check(run(p, GetUnit{"id"}).get<Unit>().name == "Second", "custom edit");
    expect(p.undo());
    struct Unregistered final : VulOperation {};
    run(p, Unregistered{}, IR_UNSUPPORTED);
    run(p, RenameFirst{"bad name"}, IR_SCHEMA);
    check(p.document().units.at(0).name == "First" && p.canRedo(), "custom edit rollback");
    expect(p.redo());
    check(p.document().units.at(0).name == "Second", "custom edit redo");
    expect(p.undo());
    expect(p.undo());
    check(p.design().environment.project_dir == "before", "restore environment");
    expect(p.undo());
    check(p.document().units.empty() && p.design().environment.project_dir.empty(), "restore design");
}
} // namespace

void testVulirOperations() {
    Project p;
    AddUnit unit{{"module","top","Top"}};
    AddNode group{"top", {"when","g",{{"expr","true"}}}};
    AddNode invalid{"bad", {"tick","t"}};
    AddNode malformed{"top", {"unknown","bad"}};
    GetDesign query;
    check(!p.applyBatch(0, {&unit,&invalid}).ok() && !p.applyBatch(0,{&unit,&malformed}).ok() &&
          !p.applyBatch(0,{&query}).ok() && p.applyBatch(0,{}).ok() && !p.canUndo() &&
          p.revision() == 0 && p.document().units.empty(), "failed batch");
    vector<AddNode> nodes;
    vector<const VulOperation *> batch{&unit, &group};
    nodes.reserve(1000);
    for (int i = 0; i < 1000; ++i)
        batch.push_back(&nodes.emplace_back("g", Node{"tick","t"+std::to_string(i)}));
    const auto start = std::chrono::steady_clock::now();
    const auto checks = p.formatChecks();
    expect(p.applyBatch(0, batch));
    std::cout << "1000 nodes in " << std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now()-start).count() << " us, checks=" << p.formatChecks()-checks << '\n';
    auto frozen = p.readRevision();
    check(p.formatChecks() == checks+1 && p.revision() == 1 && !p.applyBatch(0,{&group}).ok() &&
          p.undo().ok() && p.revision() == 2 && !p.canUndo() && p.document().units.empty() &&
          frozen.design.document.units.at(0).decls.at(0).decls.size() == 1000 &&
          p.redo().ok() && p.revision() == 3 && !p.canRedo(), "atomic history");
    history();
    subtrees();
    references();
    unitOrigins();
    partialEdits();
    extensions();
}
