// Field-level checks at the boundary. Drop the entire frontend environment
// before lowering, including all paths, line numbers and source mappings.
#include "vulcpp/declaration_args.hpp"
#include "vulcpp/ir_fields.hpp"
#include "vulcpp/reader.hpp"
#include "vulir/declaration.hpp"
#include "vulir/kinds.hpp"
#include "vulir/project.hpp"
#include "module/instance.hpp"
#include "vulcpp/project_parser.hpp"
#include "vulir/validate.hpp"

#include <iostream>
#include <set>
#include <stdexcept>

namespace {
using namespace vulir;
namespace fs = std::filesystem;
const auto root = fs::path(__FILE__).parent_path().parent_path();

void check(bool ok, const string &message) {
    if (!ok) throw std::runtime_error("VULIR field check failed: " + message);
}

Unit read(const string &relative, FileRole role = FileRole::Module) {
    const auto path = root / relative;
    Design design;
    return vulcpp::readUnit(design, path.stem().string(), path, role);
}

const Node &nth(const Unit &unit, const string &kind, size_t index = 0) {
    for (const auto &node : unit.decls)
        if (node.kind == kind && index-- == 0) return node;
    throw std::runtime_error("Missing " + kind + " in " + unit.name);
}

// No project lookup is needed for the syntax-only cases below.
Node readConnection(const string &line, const string &id = {}) {
    const auto macro = normalizeDeclaration(cppparse::findAllMacroEntries({line}).at(0));
    Node node{string(bySpelling(macro.name).name), id.empty() ? macro.name : id};
    vulcpp::readFields(node, macro);
    return node;
}

void checkCoverage() {
    std::set<string> kinds;
    size_t files = 0, edits = 0;
    Project project;
    auto compare = [&](auto &self, const vector<Node> &nodes, const vector<Declaration> &decls) -> void {
        check(nodes.size() == decls.size(), "declaration count");
        for (size_t i = 0; i < nodes.size(); ++i) {
            const auto &node = nodes[i];
            const auto &decl = decls[i];
            kinds.insert(node.kind);
            check(node.id == decl.id && bySpelling(decl.name).name == node.kind, "declaration identity or order");
            // The traversal uses the original tree. Edit a separate project so
            // no borrowed reference is invalidated when a vector is changed.
            const auto get = GetNode{node.id};
            check(project.execute(RemoveNode{node.id}).ok() &&
                  project.execute(get).status.code == ErrorCode::IR_NOT_FOUND &&
                  !project.document().origins.contains(node.id), "remove " + node.kind);
            check(project.undo().ok() && project.redo().ok() && project.undo().ok(),
                  "history for " + node.kind);
            auto restored = project.execute(get);
            check(restored.ok() && restored.get<Node>().kind == node.kind &&
                  project.document().origins.contains(node.id), "restore " + node.kind);
            ++edits;
            self(self, node.decls, decl.nested);
            self(self, node.endpoints, decl.endpoints);
            self(self, node.states, decl.states);
        }
    };
    for (const auto dir : {"example", "example-component", "regression"}) {
        for (const auto &file : fs::recursive_directory_iterator(root / dir)) {
            if (!file.is_regular_file()) continue;
            const auto &path = file.path();
            const auto ext = path.extension();
            if (ext != ".vul" && ext != ".uh" && ext != ".utb") continue;
            const auto role = ext == ".uh" ? FileRole::Header : ext == ".utb" ? FileRole::Harness :
                              path.filename() == "interface.vul" ? FileRole::Interface : FileRole::Module;
            Design design;
            const auto &unit = vulcpp::readUnit(design, path.stem().string(), path, role);
            validate(design.document);
            check(project.execute(ReplaceDesign{design}).ok(), "load " + path.string());
            project.clearHistory();
            compare(compare, unit.decls, lowerDeclarations({unit, {}}));
            check(project.checkSyntax().ok() && project.document().origins.size() == design.document.origins.size(),
                  "round trip " + path.string());
            ++files;
        }
    }
    std::cout << "VULIR coverage " << files << " units, " << kinds.size() << "/57 node kinds, "
              << edits << " node edit round trips\n";
    check(kinds.size() == 57, "incomplete VULIR 0.1 node coverage");
}
} // namespace

void testVulirFields() {
    checkCoverage();
    const Environment empty;
    auto mixed = read("example/mixed_arg_resp_order/Top.vul");
    auto &request = mixed.decls.at(0);
    check(!request.handshake && request.fields.size() == 3 &&
          request.fields[0].role == "arg" && request.fields[1].role == "resp" &&
          request.fields[2].role == "arg", "interleaved field order and implicit handshake");
    request.fields[1].name = "sum";
    request.handshake = false;
    const auto port = lowerDeclarations({mixed, empty}).at(0);
    check(port.args == vector<string>{"mixed", "handshake=false"} && port.fields[1].name == "sum" &&
          port.fields[1].role == "resp", "edited signature and explicit false");

    const auto variant = read("example/component_variants/Top.vul");
    const auto &array = nth(variant, "instance");
    check(array.dims.value() == vector<string>{"3"} && array.bindings.size() == 1 &&
          array.bindings[0].name == "STEP" && array.bindings[0].form == "coord" &&
          array.bindings[0].value == "0" && !array.attrs.contains("clock_domain"), "coordinate binding");
    const auto fifo = read("example/component_v1/typed_fifo/Top.vul");
    const auto &alias = nth(fifo, "module_alias").bindings;
    const auto &instance = nth(fifo, "instance").bindings;
    check(alias.at(0).form == "type" && alias.at(0).value == "Item" && alias.at(1).form == "param" &&
          alias.at(1).value == "2 * LANES" && instance.at(0).value == "WIDE" &&
          instance.at(1).form == "option" && instance.at(1).value == "NORMAL", "alias and instance actuals");
    check(nth(fifo, "use_child_query").attrs.at("type") == "TYPEOF(pending, Count)", "unresolved exported type");

    const auto grid = read("regression/array/Top.vul");
    const auto &edge = nth(grid, "connect", 2);
    check(edge.attrs.at("mode") == "cr_cs" && edge.from->child->indices == vector<string>{"$", "?"} &&
          edge.to->child->indices == vector<string>{"$", "?+1"}, "loop selectors");
    check(nth(grid, "connect").attrs.at("mode") == "s_cs" && !nth(grid, "connect").from->child &&
          nth(grid, "connect", 4).attrs.at("mode") == "cr_s" && !nth(grid, "connect", 4).to->child,
          "boundary direction");
    Unit rules{"module", "rules", "Rules"};
    rules.decls.push_back(readConnection("CONNECT_CR_R(dstreq=send, srcchild=lane[*], srcreq=push);"));
    rules.decls.push_back(readConnection("USE_CHILD_SERVICE(lane[0], push, first, dims=[], ARG(T) x);"));
    validateUnit(rules);
    const auto lowered = lowerDeclarations({rules, empty});
    check(lowered.at(0).name == "CONNECT_CR_R" && lowered[0].from->child->indices == vector<string>{"*"} &&
          lowered[0].from->port == "push" && lowered[0].to->port == "send",
          "outward request");
    check(!nth(grid, "use_child_service").dims && rules.decls[1].dims.value().empty() &&
          lowered[1].dims.value().empty(), "inferred versus explicitly scalar dimension");

    const auto queues = read("regression/asyncqueue/Top.vul");
    const auto &route = nth(queues, "connect_async");
    check(route.left->child && route.left->child->indices == vector<string>{"0"} && route.left->port == "inbox" &&
          route.right->queue == "a" && route.right->side == "deq" && !route.right->child &&
          nth(queues, "connect_async", 1).right->queue == "b", "four-argument and dotted async endpoints");
    check(nth(queues, "async_queue").attrs.at("enq") == "first", "async alias normalization");
    auto project = vulcpp::readProject("", (root / "regression/asyncqueue/Top.vul").string(), "");
    auto original = project.analyze();
    check(original.ok() && original.project.top_module_instance->async_routes.at(0).queue, "queue route");
    auto wrong = nth(project.document().units.back(), "connect_async");
    wrong.right = AsyncRef{"deq", Child{"a"}};
    check(project.execute(UpdateNode{wrong}).ok() && !project.analyze().ok(), "child a is not queue a");
    vector<Node> branches{{"when", "on", {{"expr", "E"}}}, {"when", "off", {{"expr", "!E"}}}};
    branches[0].decls = {readConnection("CONNECT_ASYNCQUEUE(link.enq, src.tx);", "queue_route"),
                         {"async_queue", "q", {{"name", "link"}, {"type", "T"}, {"depth", "2"}}}};
    branches[1].decls = {readConnection("CONNECT_ASYNCQUEUE(link, enq, tx);", "child_route"),
                         {"instance", "c", {{"name", "link"}, {"module", "Sender"}}}};
    vulcpp::resolveAsyncRefs(branches);
    validateUnit({"module", "m", "Conditional", branches});
    check(branches[0].decls.front().left->queue == "link" &&
          branches[1].decls.front().left->child.value().name == "link", "ambiguous conditional async port");
    const auto clocks = read("regression/clock_schedule/Top.vul");
    check(nth(clocks, "instance", 1).attrs.at("clock_phase") == "PERIOD-1" &&
          nth(clocks, "instance", 2).attrs.at("clock_domain") == "root", "explicit clock metadata");

    const auto wide = read("regression/prioritymap/Wide.vul");
    const auto &jobs = nth(wide, "priority_map");
    check(jobs.hash && jobs.hash->type == "Int<72>" && jobs.hash->expr == "Int<72>(key.band) << 64" &&
          !jobs.attrs.contains("hash") && !jobs.attrs.contains("priority_bits"), "structured hash and defaults");
    const auto interface = read("example-component/FIFO/interface.vul", FileRole::Interface);
    check(nth(interface, "require").attrs.at("message") == "DEPTH must be positive", "decoded requirement");
    const auto header = read("example/enumdemo/header.uh", FileRole::Header);
    const auto &items = nth(header, "enum").enum_items;
    check(items.at(0).value == "1" && !items.at(1).value && items.at(2).value == "7", "implicit enum values");
    const auto &record = nth(header, "struct");
    check(!record.body && record.members.at(0).type == "CoreState" && record.members.at(1).name == "code",
          "structured bundle fields");
}
