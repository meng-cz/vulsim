#include "vcpp.hpp"
#include "vulcpp/reader.hpp"
#include "vulcpp/project_parser.hpp"
#include "vulir/project.hpp"
#include "vulir/bind.hpp"
#include "vulir/navigation.hpp"
#include "module/instance.hpp"
#include "instance_graph.h"
#include "elaboration/definition.hpp"

#include <algorithm>
#include <iostream>
#include <fstream>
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

void reloadCases(const fs::path &work) {
    Design before,after;
    auto path=work/"reload";
    fs::create_directories(path);
    const auto file=path/"Reload.vul";
    std::ofstream(file) << "REGISTER(a, bool);\n";
    vulcpp::readUnit(before,"Reload",file,FileRole::Module);
    std::ofstream(file) << "REGISTER(b, bool);\nREGISTER(a, bool);\n";
    vulcpp::readUnit(after,"Reload",file,FileRole::Module);
    fs::remove(file);
    fs::remove(path);
    auto &decls=after.document.units[0].decls;
    auto old=before.document.units[0].decls[0].id;
    auto match=vulcpp::matchReload(before,after);
    check(match.matched.at(old)==decls[1].id && decls[1].id!=old,"reload match");
    decls[0].attrs["name"]="a";
    match=vulcpp::matchReload(before,after);
    check(!match.matched.contains(old) && match.ambiguous==vector<string>{old},"ambiguous reload");
    before.document.origins[old].push_back({"graph","sheet",{},{}, "object"});
    after.document.origins[decls[1].id].push_back({"graph","sheet",{},{}, "object"});
    check(vulcpp::matchReload(before,after).matched.at(old)==decls[1].id,"graph match");
    after.document.origins[decls[0].id].push_back({"graph","sheet",{},{}, "other"});
    after.document.origins[decls[0].id].push_back({"graph","sheet",{},{}, "object"});
    match=vulcpp::matchReload(before,after);
    check(!match.matched.contains(old) && match.ambiguous==vector<string>{old},"conflicting graph origins");
    before.document.origins.erase(old);
    before.document.units.front().decls.front().attrs.clear();
    check(vulcpp::matchReload(before,after).invalidated==vector<string>{old},"anonymous reload");
}

void bindingSources() {
    Node first{"register","r1",{{"name","dup"},{"type","bool"}}};
    Node second=first;
    second.id="r2";
    Unit ext{"module","sameUnit","Ext",{first,second}};
    Environment env;
    Project host;
    host.setLookup([&](const string &name) -> optional<UnitView> {
        if (name=="Ext") return UnitView{ext,env};
        return {};
    });
    check(host.execute(AddUnit{{"module","sameUnit","Local",{
        {"instance","localInstance",{{"module","Ext"},{"name","child"}}}}}}).ok() &&
          host.execute(SelectTop{"Local"}).ok(),"binding fixture");
    auto externalError=[&] {
        auto d=host.analyze().status;
        check(d.code==ErrorCode::IR_SEMANTIC && d.phase==Phase::Semantics &&
              d.sourceKey=="project/Ext" && d.unit_id==ext.id && d.node_id==ext.decls.back().id &&
              d.path.empty(),"external binding "+d.sourceKey+" "+d.path+" "+d.message);
    };
    externalError(); // Unit ID collision.
    ext.decls.back().id="localInstance";
    externalError(); // Both IDs collide.
    ext.id="remote";
    externalError(); // Node ID collision.
    ext.id="sameUnit";
    ext.decls={{"require","rule",{{"expr","false"},{"message","rejected"}}}};
    externalError();
    ext.decls={{"config","constant",{{"name","N"},{"value","UNDEFINED"}}}};
    externalError();
    ext.decls.clear();
    check(host.execute(SetBinding{"localInstance","UNKNOWN",Param("1")}).ok(),"binding override");
    auto unitError=host.analyze().status;
    check(unitError.code==ErrorCode::IR_SEMANTIC && unitError.sourceKey=="project/Ext" &&
          unitError.unit_id==ext.id && unitError.node_id.empty() && unitError.path.empty(),
          "external unit fallback "+unitError.path+" "+unitError.message);

    Project local;
    check(local.execute(AddUnit{{"module","sameUnit","Local",{first,second}}}).ok() &&
          local.execute(SelectTop{"Local"}).ok(),"local binding fixture");
    auto d=local.analyze().status;
    check(d.code==ErrorCode::IR_SEMANTIC && d.sourceKey.empty() && d.unit_id=="sameUnit" &&
          d.node_id=="r2" && d.path=="/units/0/decls/1","local binding "+d.path+" "+d.message);
}

void navigationCases() {
    auto project = vulcpp::readProject({}, {}, "regression/array/Main.utb");
    auto mesh = project.execute(FindByName{"","mesh"}).get<Rows>().items.front();
    auto id = std::get<string>(mesh.at("id"));
    auto owner = project.execute(GetLocation{id}).get<NodeLocation>().unitId;
    auto analysis = project.analyze();
    check(analysis.ok(),analysis.status.message);
    auto nav = analysis.navigation();
    auto indices = nav.find({{},owner,id});
    check(indices.size()==16 && nav.revision==project.revision() &&
          nav.requestId==analysis.requestId && nav.snapshotId.empty(),"mesh identity");
    std::set<vector<int64_t>> coords;
    std::set<vector<string>> paths;
    for (auto index : indices) {
        const auto &r = nav.at(index);
        check(r.declaration.nodeId==id && r.definition.sourceKey=="project/PE" &&
              r.path.size()==r.coordinates.size() && !r.synthetic,"mesh declaration");
        coords.insert(r.coordinates.back());
        paths.insert(r.path);
    }
    check(coords.size()==16 && paths.size()==16,"physical coordinates");
    bool hasPort=false, hasConnection=false, hasTop=false, hasSynthetic=false;
    for (const auto &r : nav.records) {
        if (r.kind==NavigationKind::Connection && !r.synthetic) {
            check(!r.declaration.nodeId.empty() && !nav.find(r.declaration).empty(),"connection source");
            hasConnection=true;
        }
        hasPort |= r.kind==NavigationKind::Port && !r.declaration.nodeId.empty();
        hasTop |= r.top && r.definition.unitId==owner;
        hasSynthetic |= r.synthetic && r.declaration.nodeId.empty();
    }
    check(hasTop && hasConnection && hasPort && hasSynthetic,"navigation coverage");
    auto rules=project.execute(ListConnections{owner}).get<Rows>();
    optional<Node> loop;
    for (const auto &row : rules.items) {
        auto n=project.execute(GetNode{std::get<string>(row.at("id"))}).get<Node>();
        if (n.from && n.from->child && n.from->child->indices==vector<string>{"$","?"}) {
            loop=std::move(n);
            break;
        }
    }
    check(loop.has_value(),"mesh loop case not found");
    loop->from->child->indices={"$","$"};
    check(project.execute(UpdateNode{*loop}).ok(),"loop fixture");
    auto loopError=project.analyze().status;
    check(!loopError.ok() && loopError.node_id==loop->id &&
          loopError.path==locate(project.document(),loop->id).path+"/from/child/indices/1",
          "loop variable location "+loopError.path+" "+loopError.message);
    auto queues = vulcpp::readProject({}, {}, "regression/asyncqueue/Main.utb");
    size_t count=0;
    for (const auto &r : queues.analyze().navigation().records)
        if (r.kind==NavigationKind::AsyncConnection) {
            check(!r.synthetic && queues.execute(GetNode{r.declaration.nodeId}).get<Node>().kind=="connect_async",
                  "async declaration");
            ++count;
        }
    check(count==2,"async routes");
    auto lane=std::get<string>(queues.execute(FindByName{"","lane"}).get<Rows>().items.front().at("id"));
    auto queueNav=queues.analyze().navigation();
    for (const string alias : {"first","second"}) {
        auto plan=queues.planRename(lane,alias);
        auto rev=queues.revision();
        check(!plan.blockers().empty() && !queues.commit(plan).ok() &&
              !queues.commit(plan,Coverage::LoadedStructureOnly).ok() &&
              !queues.canUndo() && queues.revision()==rev,"alias conflict "+alias);
        bool found=false;
        for (const auto &r : queueNav.records) {
            if (r.kind!=NavigationKind::Port || r.name!=alias) continue;
            check(!r.synthetic && !queueNav.find(r.declaration).empty(),"synthetic queue alias");
            auto n=queues.execute(GetNode{r.declaration.nodeId}).get<Node>();
            check(n.kind=="async_queue" && n.attrs.at("enq")==alias,"alias source");
            found=true;
        }
        check(found,"missing alias "+alias);
    }
    bool testedIndices=false;
    for (const auto &r : queueNav.records) {
        if (r.kind!=NavigationKind::AsyncConnection) continue;
        auto n=queues.execute(GetNode{r.declaration.nodeId}).get<Node>();
        if (!n.left->child) std::swap(n.left,n.right);
        if (n.left->child->indices!=vector<string>{"0"}) continue;
        const auto base=locate(queues.document(),n.id).path;
        for (string side : {"left","right"}) {
            auto &child=*(side=="left" ? n.left : n.right)->child;
            auto verify=[&](const string &suffix) {
                check(queues.execute(UpdateNode{n}).ok(),"async update");
                auto d=queues.analyze().status;
                check(suffix.empty() ? d.ok() :
                      !d.ok() && d.sourceKey.empty() && d.unit_id==r.declaration.unitId &&
                      d.node_id==n.id && d.path==base+"/"+side+"/child/"+suffix,
                      "async index location "+d.path+" "+d.message);
                check(queues.undo().ok(),"async undo");
            };
            for (string expr : {"NOT_A_DIM","2","-1"}) {
                child.indices={expr};
                verify("indices/0");
            }
            child.indices.clear();
            verify("indices");
            child.indices={"0"};
            child.name="missing";
            verify("name");
            child.name="lane";
            verify({});
            std::swap(n.left,n.right);
        }
        testedIndices=true;
        break;
    }
    check(testedIndices,"missing lane[0] connection");
    // A provider may use exactly the same IDs as local declarations.
    Project external;
    Node broken{"connect","same",{{"mode","cr_cs"}}};
    broken.from=ChildPort("missing","out");
    broken.to=ChildPort("other","in");
    Unit faulty{"module","sameUnit","Faulty",{broken}};
    Environment env;
    external.setLookup([&](const string &name) -> optional<UnitView> {
        if (name=="Faulty") return UnitView{faulty,env,nullptr,"pkg/local"};
        return {};
    });
    check(external.execute(AddUnit{{"module","sameUnit","Host",{
        {"instance","same",{{"module","Faulty"},{"name","child"}}}}}}).ok() &&
        external.execute(SelectTop{"Host"}).ok(),"provider fixture");
    auto status=external.analyze().status;
    check(!status.ok() && status.sourceKey=="project/Faulty" && status.unit_id=="sameUnit" &&
          status.node_id=="same" && status.path=="/from/child/name",
          "provider diagnostic "+status.path+" "+status.message);
    faulty.decls[0].id="extConn";
    faulty.decls[0].from.reset();
    status=external.analyze().status;
    check(!status.ok() && status.sourceKey=="project/Faulty" && status.unit_id=="sameUnit" &&
          status.node_id=="extConn" && status.path=="/from","external validation "+status.path+" "+status.message);
    faulty.decls[0].attrs["mode"]="invalid";
    auto rejected=external.planLoadUnits({"Faulty"});
    check(!rejected.blockers().empty() && rejected.blockers()[0].sourceKey=="project/Faulty" &&
          rejected.blockers()[0].node_id=="extConn" && rejected.blockers()[0].path=="/mode",
          "external load validation");
    faulty.decls.clear();
    auto loaded=external.planLoadUnits({"Faulty"});
    auto mapped=external.analyze().navigation();
    check(loaded.blockers().empty() && loaded.loadedUnits().at(0).sourceKey=="project/Faulty" &&
          loaded.loadedUnits()[0].hostSourceKey=="pkg/local" &&
          mapped.find({loaded.loadedUnits()[0].sourceKey,"sameUnit",{}}).size()==1,"provider key continuity");
    Project arrays;
    Design d;
    Node first{"instance","one",{{"module","Leaf"},{"name","a"}}};
    first.dims = {"2"};
    Node second = first;
    second.id="two";
    second.attrs["name"]="b";
    d.document.units={{"module","top","Top",{first,second}},{"module","leaf","Leaf"}};
    d.document.entry=Entry{"Top"};
    check(arrays.execute(ReplaceDesign{d}).ok(),"array install");
    auto physical = arrays.analyze().navigation();
    for (auto [key,name] : {std::pair{"one","a"},std::pair{"two","b"}}) {
        auto group = physical.find({{},"top",key});
        check(group.size()==2,"prototype identity");
        for (size_t i=0; i<group.size(); ++i) {
            auto &row = physical.at(group[i]);
            check(row.path.back()==concreteInstanceName(name,{ConfigRealValue(i)}) &&
                  row.coordinates.back()==vector<int64_t>{int64_t(i)},"prototype path");
        }
    }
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
    auto load=project.planLoadUnits({"Producer","Consumer"});
    check(load.blockers().empty() && project.commit(load).ok(),"load prodcon");
    auto complete=project.execute(FindReferences{instanceId}).get<References>();
    auto found=std::ranges::find(project.document().units,"Consumer",&Unit::name);
    check(found!=project.document().units.end(),"missing Consumer");
    auto consumer=*found;
    auto widen = [&](auto &&self,vector<Node> &nodes) -> void {
        for (auto &n : nodes) {
            if (n.kind=="service" && n.attrs.at("name")=="recv") n.fields.at(0).type="uint32_t";
            self(self,n.decls);
        }
    };
    widen(widen,consumer.decls);
    check(project.execute(UpdateUnit{consumer}).ok(),"signature fixture");
    const auto mismatch=project.analyze().status;
    const auto base=locate(project.document(),partial.ids.front()).path;
    check(!mismatch.ok() && mismatch.node_id==partial.ids.front() && mismatch.path==base &&
          mismatch.related==vector<string>{base+"/from",base+"/to"} && project.undo().ok(),
          "signature mismatch location "+mismatch.path+" "+mismatch.message);
    check(complete.complete && complete.ids==partial.ids && project.analyze().ok() && project.undo().ok() &&
          !project.execute(FindReferences{instanceId}).get<References>().complete,"load and undo prodcon");
    project.clearHistory();
    const auto revision=project.revision();
    const auto baselineView=project.analyze().view().json();
    auto plan=project.planRename(instanceId,"sink");
    check(plan.changes().size()==3 && !plan.gaps().empty() && plan.blockers().empty() &&
          !project.canUndo() && project.revision()==revision && project.execute(GetUnit{topId}).get<Unit>().name=="TopModule",
          "prodcon rename preview");
    auto renamed=project.commit(plan,Coverage::LoadedStructureOnly);
    check(renamed.ok() && renamed.changes.modified.size()==3 && project.revision()==revision+1 &&
          project.analyze().ok() && project.undo().ok() && !project.canUndo() &&
          project.analyze().view().json()==baselineView,"prodcon rename and undo");
    check(project.execute(SetAttribute{instanceId,"name","sink"}).ok(),"low level rename");
    const auto failed=project.analyze();
    const auto &diag=failed.status;
    check(!failed.ok() && diag.phase==Phase::Semantics && diag.sourceKey.empty() &&
          diag.unit_id==topId && diag.node_id==partial.ids.front() &&
          diag.path==locate(project.document(),partial.ids.front()).path+"/to/child/name",
          "missing child diagnostic "+diag.path+" "+diag.message);
    check(project.undo().ok(),"undo partial rename");
    project.clearHistory();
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
    vulcomponent::PackageReader legacy = vulcpp::readPackage;
    auto read = [legacy](const string &name, const fs::path &file, FileRole role, const vulcomponent::Selection *model) {
        auto unit = legacy(name, file, role, model);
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
            check(lane.definition->external() == rtl && result.selection(lane)->implementation.source ==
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
    reloadCases(argv[1]);
    bindingSources();
    navigationCases();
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
