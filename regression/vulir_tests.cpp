#include "vcpp.hpp"
#include "vulcpp/reader.hpp"
#include "vulcpp/project_parser.hpp"
#include "vulir/project.hpp"
#include "vulir/bind.hpp"
#include "module/instance.hpp"
#include "instance_graph.h"
#include "elaboration/definition.hpp"

#include <algorithm>
#include <iostream>
#include <stdexcept>

void testVulirFields();
void testVulirPipelines();

namespace {
using namespace vulir;
namespace fs = std::filesystem;
using Backend = VulComponentBackend;

void check(bool ok, const string &message) {
    if (!ok) throw std::runtime_error("VULIR project check failed: " + message);
}

void detach(Design &design) {
    design.document.origins.clear();
    design.environment.sources.clear();
    design.environment.project_dir.clear();
}

void prodcon() {
    auto project = vulcpp::readProject({}, {}, "example/prodcon/Main.utb");
    check(!project.canUndo() && !project.canRedo(), "fresh import must have an empty history");
    const auto topUnit = project.execute(ListUnits{"module"}).get<Rows>().items.at(0);
    const auto topId = std::get<string>(topUnit.at("id"));
    const auto cons = project.execute(FindByName{topId,"cons"}).get<Rows>().items.at(0);
    const auto instanceId = std::get<string>(cons.at("id"));
    const auto partial = project.execute(FindReferences{instanceId}).get<References>();
    check(!partial.complete && partial.ids.size()==2 && !project.canUndo(), "prodcon lazy reference coverage");
    const auto id = project.document().units.back().decls.back().id;
    const auto original = project.execute(GetNode{id});
    check(original.ok() && project.document().origins.contains(id), "imported declaration");
    check(project.execute(RemoveNode{id}).ok() && !project.document().origins.contains(id),
          "remove imported declaration and origin");
    check(project.undo().ok() && project.document().origins.contains(id) &&
          project.document().units.back().decls.back().kind == original.get<Node>().kind,
          "undo imported declaration removal");
    auto design = project.design();
    check(design.document.entry->top == "TopModule" && design.document.entry->harness.has_value(), "project paths");
    auto lazy = elaborate(design, {}, Backend::Simulation, {}, nullptr, project.lookup());
    const auto &reference = *lazy.top_module_instance;
    check(reference.concrete_connections.size() == 2, "producer routing");
    // Materialize the same design as a closed document. The provider is no
    // longer passed to Core and the input file locations are discarded.
    for (const string child : {"Producer", "Consumer"})
        vulcpp::readUnit(design, child, fs::path("example/prodcon") / (child + ".vul"), FileRole::Module);
    detach(design);
    Project editor;
    check(editor.execute(ReplaceDesign{design}).ok(),"install loaded prodcon");
    const auto resolved = editor.execute(FindReferences{instanceId}).get<References>();
    check(resolved.complete && resolved.ids==partial.ids, "prodcon loaded structural references");
    auto first = editor.execute(GetConnectionEndpoints{resolved.ids.front()}).get<References>();
    check(first.from && first.to && first.to->port=="recv" && first.edges.size()==4, "prodcon endpoints");
    check(editor.execute(DisconnectAll{instanceId}).ok() && editor.undo().ok() &&
          editor.analyze().ok(), "prodcon routing after undo");
    auto &decls = design.document.units.back().decls;
    check(decls.size() == 4 && decls[1].attrs.at("name") == "even_ready" &&
          decls[2].kind == "version" && decls[3].kind == "version", "both Consumer implementations");
    auto ready = [&](const VulStaticModuleInstance &top) {
        const auto &consumer = *ConcreteChildIndex(top).at("cons");
        check(consumer.services.at("recv").has_handshake, "Consumer handshake");
        return consumer.serv_logic_blocks.at("recv").cond_codelines;
    };
    auto baseline = elaborate(design);
    const auto &top = *baseline.top_module_instance;
    check(top.update_seq == reference.update_seq && ready(top) == ready(reference) &&
          top.concrete_connections.size() == reference.concrete_connections.size(), "detached project equivalence");
    decls[1].attrs["name"] = "always_ready";
    // An unselected implementation may name a missing dependency.
    decls[2].decls.push_back({"instance", "missing", {{"module", "NoSuchModule"}, {"name", "unused"}}});
    check(ready(*elaborate(design).top_module_instance) != ready(top), "version selection");
    decls[1].attrs["name"] = "even_ready";
    try { elaborate(design); }
    catch (const VulException &e) {
        if (string(e.what()).find("NoSuchModule") != string::npos) return;
        throw;
    }
    throw std::runtime_error("selected version did not resolve its dependency");
}

void components(const fs::path &dir) {
    vulcomponent::Imports imports({}, {(dir / "library").string()});
    auto read = [](const string &name, const fs::path &file, FileRole role, const vulcomponent::Selection *model) {
        auto unit = vulcpp::readPackage(name, file, role, model);
        detach(unit);
        return unit;
    };
    auto build = [&](const Design &design, Backend backend) {
        return elaborate(design, imports, backend, {}, nullptr, {}, read);
    };
    auto project = vulcpp::readProject({}, {}, "example/component_variants/Main.utb");
    auto design = project.design();
    detach(design);
    design.document.imports.push_back({"library", "library.0"});
    for (const auto backend : {Backend::Simulation, Backend::RTL}) {
        auto result = build(design, backend);
        const auto &lanes = result.top_module_instance->children;
        check(lanes.size() == 3, "array expansion");
        for (int i = 0; i < 3; ++i) {
            const auto &lane = *lanes.at(i);
            check(lane.bindings.parameters.at("STEP") == i && lane.bindings.parameters.at("DELTA") == i * 2,
                  "StepCounter coordinate");
            const bool rtl = backend == Backend::RTL;
            check(lane.definition->external() == rtl && lane.component->implementation.source ==
                  (rtl ? (i ? "rtl/Active.sv" : "rtl/Zero.sv") : (i ? "sim/Counting.vul" : "sim/Constant.vul")),
                  "StepCounter provider");
            if (!rtl && i) {
                check(lane.roms.at(0).init_path == "sim/table.hex" &&
                      lane.children.at(0)->roms.at(0).init_path == "sim/private/table.hex" &&
                      lane.roms.at(0).resource->bytes == "01\n02\n" &&
                      lane.children.at(0)->roms.at(0).resource->bytes == "03\n04\n",
                      "package resources independent of source locations");
            }
        }
    }

    auto async = vulcpp::readProject({}, "example/component_async/Top.vul", {});
    auto async_design = async.design();
    detach(async_design);
    auto result = build(async_design, Backend::RTL);
    const auto &top = *result.top_module_instance;
    const auto &io = *top.children.at(0);
    check(io.clock_domain == "io" && io.clock_div == 2 && io.clock_id != top.clock_id &&
          top.async_routes.size() == 2 && io.bindings.parameters.at("OFFSET") == 17, "AsyncRelay clocks and routes");
}

void fifo() {
    Design design;
    auto &unit = vulcpp::readUnit(design, "FIFO", "example-component/FIFO/interface.vul", FileRole::Interface);
    detach(design);
    for (int flush : {0, 1}) {
        VulStaticProject project;
        VulArguments args;
        args.values["ENABLE_FLUSH"] = flush;
        args.booleans.insert("ENABLE_FLUSH");
        VulBindingContext binding{project.global_configlib, project.global_bundlelib, args};
        auto preview = bindModule({unit, design.environment}, project.global_names, binding, true);
        check(preview.interface_only && preview.bindings.exported_values.at("Size") == 16 &&
              preview.bindings.exported_types.at("Count") == "Int<5>" &&
              std::ranges::any_of(preview.services, [](const auto &port) { return port.name == "flush"; }) == bool(flush),
              "FIFO interface exports and conditional ports");
    }
}

void headers(const fs::path &dir) {
    auto project = vulcpp::readProject({}, (dir / "Counter.vul").string(), {});
    auto design = project.design();
    auto &units = design.document.units;
    check(units.at(1).dependencies == vector<string>{units.at(0).id}, "header include graph");
    std::swap(units[0], units[1]);
    detach(design);
    check(elaborate(design, {}, Backend::RTL).global_configlib.at("BITS") == 8, "reordered headers");
}

void harnessPorts() {
    auto project = vulcpp::readProject({}, {}, "regression/pipeline_callbacks/Main.utb");
    auto valid = project.analyze();
    check(valid.ok(), valid.status.message);
    check(valid.state == ProjectState::Valid, "matched harness must pass semantic checking");
    const auto &take = valid.project.test_harness.services.at("take");
    check(take.has_handshake && !take.cond.empty() && take.cond_debug.valid(),
          "missing source location for TestMain ready condition");

    const auto harness = project.document().units.back();
    auto findPort = [&](const string &name) {
        auto found = std::ranges::find_if(harness.decls, [&](const Node &node) {
            return node.attrs.contains("name") && node.attrs.at("name") == name;
        });
        check(found != harness.decls.end(), "missing test port " + name);
        return *found;
    };
    auto request = findPort("ping");
    request.fields[0].name = "inputValue";
    request.fields[1].name = "outputValue";
    check(project.execute(UpdateNode{request}).ok(), "rename test arguments");
    const auto renamed = project.analyze();
    check(renamed.ok() && renamed.project.test_harness.requests.at("ping").signatureArgNameList() ==
          "inputValue, outputValue" && renamed.project.top_module_instance->services.at("ping").signatureArgNameList() ==
          "x, y", "harness and DUT retain their own parameter names");
    check(project.undo().ok(), "restore harness parameters");
    auto reject = [&](const string &name, const string &error, auto change) {
        Node port = findPort(name);
        change(port);
        check(project.execute(UpdateNode{port}).ok() && project.checkSyntax().ok(), "edit test port " + name);
        const auto d = project.check(CheckLevel::Semantics);
        check(d.code == ErrorCode::IR_SEMANTIC && d.unit_id == harness.id && d.node_id == port.id &&
              d.message.find(error) != string::npos, "expected " + error + ", got " + d.message);
        check(project.undo().ok(), "undo test port " + name);
    };
    reject("ping", "REQUEST 'missing' not found", [](Node &n) { n.attrs["name"] = "missing"; });
    reject("ping", "REQUEST 'ping' signature mismatch", [](Node &n) { n.fields.pop_back(); });
    reject("ping", "REQUEST 'ping' signature mismatch", [](Node &n) { std::swap(n.fields[0], n.fields[1]); });
    reject("echo", "SERVICE 'echo' signature mismatch", [](Node &n) { n.dims = vector<string>{"2"}; });
    reject("result", "QUERY 'result' return type mismatch", [](Node &n) { n.attrs["type"] = "bool"; });
}
} // namespace

int main(int argc, char **argv) try {
    check(argc == 2, "expected test project path");
    testVulirFields();
    testVulirPipelines();
    prodcon();
    fifo();
    components(argv[1]);
    headers(argv[1]);
    harnessPorts();
    std::cout << "VULIR frontend and elaboration checks passed\n";
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
