#include "vulir/project.hpp"
#include <iostream>
#include <stdexcept>

void testVulirOperations();
void testVulirGeneration(const std::filesystem::path &);

namespace {
using namespace vulir;
using enum ErrorCode;

void testChecks() {
    using enum ProjectState;
    Project p;
    auto require = [](bool condition, const string &message) {
        if (!condition) throw std::runtime_error("VULIR checks: " + message);
    };
    auto execute = [&](const VulOperation &op) {
        auto result = p.execute(op);
        require(result.ok(), result.status.path + " " + result.status.message);
        return result;
    };
    auto empty = p.assess(Editable);
    require(empty.ok() && empty.state == Editable && !empty.entry && !empty.target, "empty draft");
    execute(AddUnit{{"harness", "unfinished"}});
    auto draft = execute(GetDesign{}).get<Design>();
    Project reopened;
    require(reopened.execute(ReplaceDesign{draft}).ok() && reopened.assess(Editable).ok(),
            "storing an incomplete design");
    auto incomplete = reopened.assess(Valid);
    require(!incomplete.ok() && incomplete.state == Editable && incomplete.status.code == IR_SCOPE &&
            incomplete.status.unit_id == "unfinished", "incomplete design passed semantic checks");
    require(p.undo().ok(), "undo incomplete unit");
    execute(AddUnit{{"module", "top", "Top"}});
    execute(AddUnit{{"module", "child", "Child"}});
    require(p.check(CheckLevel::Semantics).code == IR_ENTRY, "missing entry");
    execute(SelectTop{"Top"});
    execute(AddImport{{"library", "lib"}});
    auto dependency = p.check(CheckLevel::Semantics);
    require(dependency.code == IR_IMPORT && dependency.path == "/imports/0/slot" &&
            dependency.phase == Phase::Semantics, "unbound library slot");
    require(p.undo().ok(), "undo import");
    execute(AddNode{"top", {"when", "guard", {{"expr", "false"}}}});
    execute(AddNode{"guard", {"instance", "inst", {{"module", "Missing"}, {"name", "sub"}}}});
    require(p.check(CheckLevel::Format).ok() && p.check(CheckLevel::Syntax).ok(), "unresolved child");
    auto inactive = p.analyze();
    require(inactive.ok() && inactive.state == Valid && inactive.entry->top == "Top" &&
            inactive.target->backend == "rtl" && inactive.reachable == vector<string>{"top"} &&
            inactive.unreachable == vector<string>{"child"}, "inactive branch " + inactive.status.message);
    BuildOptions strict;
    strict.require_reachable = true;
    auto rejected = p.assess(Buildable, strict);
    require(rejected.state == Editable && !rejected.ok() && inactive.state == Valid,
            "strict context reused another context's result");
    auto error = rejected.status;
    require(error.code == IR_UNREACHABLE && error.unit_id == "child" && error.path == "/units/1",
            "unreachable module");
    auto guard = execute(GetNode{"guard"}).get<Node>();
    guard.attrs["expr"] = "true";
    execute(UpdateNode{guard});
    error = p.check(CheckLevel::Semantics);
    require(p.checkSyntax().ok() && error.code == IR_SEMANTIC && error.message.find("Missing") != string::npos,
            "active missing module " + error.message);
    execute(UpdateNode{{"instance", "inst", {{"module", "Child"}, {"name", "sub"}}}});
    auto active = p.analyze(strict);
    require(active.ok() && active.reachable == vector<string>{"top", "child"} && active.unreachable.empty(),
            "reachable module " + active.status.message);
    Node link{"connect", "link", {{"mode", "cr_r"}}};
    link.from = Endpoint{"missing", Child{"sub"}};
    link.to = Endpoint{"out"};
    execute(AddNode{"top", link});
    error = p.check(CheckLevel::Semantics);
    require(p.checkSyntax().ok() && error.code == IR_SEMANTIC, "expanded connection " + error.message);
    require(p.undo().ok() && p.assess(Valid, strict).state == Valid, "undo invalid connection");
    require(p.redo().ok() && p.assess(Valid, strict).state == Editable, "stale validity after redo");
    require(p.undo().ok(), "restore connection");
    execute(RemoveUnit{"top"});
    require(p.checkSyntax().code == IR_ENTRY, "stale top");
    strict.entry = Entry{"Child"};
    require(p.check(CheckLevel::Syntax, strict).ok() && p.check(CheckLevel::Semantics, strict).ok() &&
            p.document().entry->top == "Top", "temporary entry override");
    require(p.assess(Valid).state == Editable, "temporary entry leaked into default context");
}
} // namespace

int main(int argc, char **argv) try {
    if (argc != 2) return 2;
    testVulirOperations();
    testChecks();
    testVulirGeneration(argv[1]);
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
