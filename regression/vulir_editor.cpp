// Model-only regression for projected reads, reversible edits and structural references.
#include "vulir/operations.hpp"
#include <iostream>
#include <stdexcept>

namespace {
using namespace vulir;
void check(bool ok, const string &message) {
    if (!ok) throw std::runtime_error(message);
}
OperationResult run(Project &p, const VulOperation &cmd) {
    auto r = p.execute(cmd);
    check(r.ok(), r.status.message);
    check(r.revision == p.revision(), "revision mismatch");
    return r;
}
Node node(Project &p, string id) { return run(p, GetNode{id}).get<Node>(); }
void browsing() {
    Project p;
    Node a{"register","a",{{"name","pc"},{"type","Int<64>"}}};
    a.reset = Code{"pc = 0;"};
    Node w{"when","w",{{"expr","true"}}};
    w.decls = {a,{"wire","b",{{"name","valid"},{"type","bool"}}}};
    run(p,AddUnit{{"module","cpu","CPU",{w}}});
    p.clearHistory();
    auto rev = p.revision();
    ListNodes q{"cpu"};
    q.fields = {"id","kind","name","type","dims"};
    q.kinds = {"wire","register"};
    q.recursive = true;
    auto rows = run(p,q).get<Rows>();
    check(rows.items.size()==2 && !rows.items[0].contains("reset") && !rows.items[0].contains("dims") &&
          std::get<string>(rows.items[0].at("name"))=="pc","projection");
    q.maxDepth=1;
    check(run(p,q).get<Rows>().items.empty(),"depth");
    check(run(p,GetLocation{"a"}).get<NodeLocation>().parentId=="w","parent");
    check(run(p,GetChildren{"w"}).get<Rows>().items.size()==2,"children");
    check(run(p,GetParent{"w"}).get<Rows>().items.size()==1,"unit parent");
    check(run(p,FindByName{"cpu","valid"}).get<Rows>().items.size()==1,"name");
    check(run(p,FindByKind{"cpu","wire"}).get<Rows>().items.size()==1,"kind");
    check(run(p,ListUnits{"module"}).get<Rows>().items.size()==1,"unit list");
    check(run(p,GetStatistics{}).get<Statistics>().nodes==3,"statistics");
    check(run(p,GetNodes{{"b","a"}}).get<vector<Node>>().front().id=="b","order");
    auto slim = run(p,GetNodes{{"a","b","a"},{"id","name"}}).get<Rows>();
    check(slim.items.size()==3 && !slim.items[0].contains("reset"),"batch projection");
    check(!p.execute(GetNodes{{"b","bad"}}).ok() && !p.canUndo() && rev==p.revision(),"query history");
    run(p,PatchNode{"a",{{"attrs.type","Int<128>"}}});
    check(node(p,"a").reset->text=="pc = 0;","patch preserved code");
    check(p.undo().ok() && node(p,"a").attrs.at("type")=="Int<64>" && p.redo().ok() &&
          node(p,"a").attrs.at("type")=="Int<128>","patch undo");
    run(p,SetDimensions{"a",vector<string>{}});
    check(node(p,"a").dims->empty(),"explicit scalar");
    run(p,UnsetAttribute{"a","dims"});
    check(!node(p,"a").dims,"unset dimensions");
    run(p,SetCode{"a","reset",""});
    check(node(p,"a").reset->text.empty(),"explicit empty code");
    run(p,SetAttribute{"a","ports","0"});
    check(std::get<string>(run(p,GetFields{"a",{"attrs.ports"}}).get<Rows>().items.at(0).at("attrs.ports"))=="0","zero");
    check(!p.execute(UnsetAttribute{"a","type"}).ok(),"required attr");
    run(p,PatchUnit{"cpu",{{"name","Cpu2"}}});
    check(p.document().units[0].name=="Cpu2" && node(p,"w").decls.size()==2,"patch unit");
    run(p,AddNode{"cpu",{"request","rq",{{"name","send"}}}});
    run(p,SetAttribute{"rq","handshake",false});
    check(p.undo().ok() && !node(p,"rq").handshake && p.redo().ok(),"absent boolean restored");
    check(node(p,"rq").handshake==false,"explicit false");
    run(p,InsertField{"rq", Field{"arg","a","bool"}});
    run(p,InsertField{"rq", Field{"resp","b","bool"}});
    run(p,MoveField{"rq",1,0});
    check(node(p,"rq").fields[0].name=="b","field move");
    run(p,UpdateField{"rq",1,Field{"arg","c","bool"}});
    run(p,RemoveField{"rq",0});
    check(node(p,"rq").fields[0].name=="c","field edit");
    run(p,AddNode{"cpu",{"struct","record",{{"name","Packet"}}}});
    run(p,InsertField{"record",Member{"flag","bool",{}}});
    check(!p.execute(RemoveField{"record",2}).ok() && node(p,"record").members.size()==1,"member bounds");
}
void tree() {
    Project p;
    Node a{"register","a",{{"name","a"},{"type","bool"}}};
    Node b{"register","b",{{"name","b"},{"type","bool"}}};
    run(p,AddUnit{{"module","m","M",{a,b}}});
    run(p,SetOrigins{"a",{{"graph","graph",{},{}, "a"}}});
    Environment env;
    env.sources["m"].declarations["a"] = {5,2};
    run(p,SetEnvironment{env});
    auto rev = p.revision();
    run(p,WrapNodes{{"a","b"},When("EN","cond")});
    check(node(p,"cond").decls[1].id=="b" && !p.execute(MoveNode{"cond","cond"}).ok(),"cycle");
    check(p.undo().ok() && p.revision()==rev+2 && p.document().units[0].decls.size()==2 && p.redo().ok(),"wrap undo");
    run(p,MoveNode{"b","cond",Before("a")});
    check(node(p,"cond").decls[0].id=="b","before");
    auto ids = run(p,CloneNode{"cond","other"}).get<IdMap>();
    check(ids.size()==3 && ids.at("a")!="a" && p.document().origins.contains(ids.at("a")),"clone metadata");
    check(p.undo().ok() && !p.document().origins.contains(ids.at("a")) && p.redo().ok(),"clone undo");
    auto units = run(p,CloneUnit{"m","module.M2"}).get<IdMap>();
    check(units.size()==7 && p.document().units[1].name=="M2" &&
          p.design().environment.sources.at("module.M2").declarations.contains(units.at("a")),"clone unit");
    run(p,MoveUnit{"module.M2",Before("m")});
    run(p,MoveNode{"a","module.M2"});
    check(run(p,GetLocation{"a"}).get<NodeLocation>().unitId=="module.M2" && p.undo().ok() &&
          p.design().environment.sources.at("m").declarations.contains("a"),"move across units");
    run(p,UnwrapNode{"cond"});
    check(p.document().units[1].decls[0].id=="b" && p.undo().ok() && node(p,"cond").decls.size()==2,"unwrap");
    run(p,InsertBefore{"a",{"tick","before"}});
    run(p,InsertAfter{"a",{"tick","after"}});
    check(node(p,"cond").decls[3].id=="after","insert around");
    run(p,ReplaceSubtree{"cond",When("OTHER")});
    check(node(p,"cond").decls.empty() && !p.document().origins.contains("a") && p.undo().ok() &&
          p.document().origins.contains("a"),"replace origins");
    Node pipe{"staged_pipeline","pipe",{{"name","p"}}};
    pipe.decls = {{"stage","s1",{{"name","s1"}}},{"stage","s2",{{"name","s2"}}}};
    pipe.endpoints = {{"ireg","io",{{"type","bool"},{"name","in"}}}};
    pipe.decls[0].states = {{"state","st",{{"type","bool"},{"name","flag"}}}};
    run(p,AddNode{"m",pipe});
    check(run(p,GetLocation{"io"}).get<NodeLocation>().list==ChildList::Endpoints &&
          run(p,GetLocation{"st"}).get<NodeLocation>().list==ChildList::States,"location lists");
    run(p,MoveNode{"st","s2",0,ChildList::States});
    check(node(p,"s2").states[0].id=="st" && p.undo().ok() && node(p,"s1").states[0].id=="st","state move");
    run(p,MoveNode{"s2","pipe",Before("s1")});
    check(node(p,"pipe").decls.front().id=="s2","move stage");
}
void hardware() {
    Project p;
    Node iface{"interface","iface"};
    iface.decls = {{"request","out",{{"name","output"}}}};
    run(p,AddUnit{{"module","top","Top",{iface}}});
    run(p,CreateInstance{"top","prod","Producer","prod"});
    run(p,CreateInstance{"top","cons","Consumer","cons"});
    auto automatic = run(p,Connect(ChildPort("prod","send"),ChildPort("cons","recv"))).get<Rows>();
    check(node(p,std::get<string>(automatic.items.at(0).at("id"))).attrs.at("mode")=="cr_cs" && p.undo().ok(),
          "inferred connection scope");
    run(p,Connect{"top","c1",ChildPort("prod","send"),ChildPort("cons","recv")});
    run(p,Connect{"top","c2",ChildPort("cons","output"),LocalPort("output")});
    auto refs = [&](const VulOperation &op) { return run(p,op).get<References>(); };
    auto uses = refs(FindReferences{"cons"});
    check(uses.ids==vector<string>{"c1","c2"} && !uses.complete,"partial references");
    check(node(p,"c2").attrs.at("mode")=="cr_r","local request mode");
    run(p,AddUnit{{"module","producer","Producer",{{"request","send",{{"name","send"}}}}}});
    run(p,AddUnit{{"module","consumer","Consumer",{{"service","recv",{{"name","recv"}}},
                                                  {"request","send2",{{"name","output"}}}}}});
    check(refs(GetDependencies{"cons"}).ids==vector<string>{"consumer"},"instance target");
    check(refs(GetModuleInstances{"consumer"}).ids==vector<string>{"cons"},"reverse instance");
    check(refs(GetDependents{"send"}).ids==vector<string>{"c1"},"port");
    check(refs(GetConnectedPorts{"recv"}).ids==vector<string>{"send"},"opposite port");
    check(refs(GetConnectionEndpoints{"c1"}).complete && refs(GetRelatedConnections{"cons"}).ids.size()==2,"endpoints");
    check(run(p,ListConnections{"top"}).get<Rows>().items.size()==2,"connection list");
    run(p,DisconnectAll{"cons"});
    check(run(p,ListConnections{"top"}).get<Rows>().items.empty() && p.undo().ok() && node(p,"c1").from,"disconnect undo");
    run(p,Reconnect{"c1",Target{ChildPort("newCons","recv",{"*","1"})}});
    check(node(p,"c1").to->child->indices.size()==2 && p.undo().ok(),"reconnect");
    run(p,Connect{"top","partial",ChildPort("prod","send"),std::nullopt});
    check(!refs(GetConnectionEndpoints{"partial"}).complete,"incomplete wire");
    run(p,Disconnect{"partial"});
    run(p,ExposeChildPort{"top","public",ChildPort("cons","recv"),"receive"});
    check(node(p,"public").kind=="use_child_service","expose");
    run(p,UnexposeChildPort{"public"});
    run(p,AddNode{"top",{"async_queue","queue",{{"name","a"},{"type","bool"},{"depth","4"}}}});
    run(p,ConnectAsync{"top","async",AsyncPort(ChildPort("cons","inbox")),QueueEnd("a","deq")});
    check(refs(GetRelatedConnections{"queue"}).ids==vector<string>{"async"},"queue relation");
    run(p,Reconnect{"async",Target{QueueEnd("a","enq")}});
    check(node(p,"async").right->side=="enq","async reconnect");
    run(p,Disconnect{"async"});
    run(p,SetInstanceShape{"cons",{"2","3"}});
    run(p,SetClockConfig{"cons","slow","2","0"});
    run(p,SetBinding{"cons","WIDTH",Param("4")});
    run(p,SetBinding{"cons","WIDTH",Param("13")});
    run(p,AddNode{"consumer",{"type_parameter","arg",{{"name","T"}}}});
    run(p,AddUnit{{"header","types","",{{"alias","packet",{{"name","Packet"},{"type","bool"}}}}}});
    run(p,SetBinding{"cons","T",TypeArg("Packet")});
    check(refs(FindReferences{"arg"}).ids==vector<string>{"cons"} &&
          refs(FindReferences{"packet"}).ids==vector<string>{"cons"},"binding references");
    run(p,SetBinding{"cons","MODE",OptionArg("FAST")});
    run(p,SetBinding{"cons","N",Coord("1")});
    check(run(p,GetBindings{"cons"}).get<vector<Binding>>().size()==4,"typed bindings");
    run(p,RemoveBinding{"cons","N"});
    run(p,ClearBindings{"cons"});
    run(p,ReplaceInstance{"cons","Other"});
    check(node(p,"cons").bindings.empty() && node(p,"cons").attrs.at("clock_div")=="2" &&
          node(p,"cons").dims->size()==2,"instance changes");
    check(!p.execute(ReplaceInstance{"out","Other"}).ok(),"wrong target");
    run(p,AddImport{{"asset","table"}});
    run(p,AddNode{"top",{"rom","memory",{{"name","rom"},{"size","2"},{"data_width","8"},{"init","table"}}}});
    check(refs(GetReferencedAssets{"top"}).ids==vector<string>{"table"} &&
          run(p,ListImports{}).get<Rows>().items.size()==1,"assets");
    run(p,AddUnit{{"header","base"}});
    Unit h{"header","header"};
    h.dependencies={"base"};
    run(p,AddUnit{h});
    check(refs(GetDependencyGraph{"header"}).edges.at(0).target=="base","headers");
    run(p,WrapNodes{{"cons"},When("ENABLE","yes")});
    run(p,CloneNode{"yes","no"});
    check(!refs(FindReferences{"cons"}).complete && !p.execute(DisconnectAll{"cons"}).ok(),"ambiguous instances");
}
void versions() {
    Project p;
    Node api{"interface","api"};
    api.decls = {{"parameter","width",{{"name","WIDTH"},{"default","8"}}}};
    run(p,AddUnit{{"module","m","Mod",{api,{"use_version","use",{{"name","V1"}}},
        {"version","v1",{{"name","V1"}}}}}});
    auto ids = run(p,DuplicateVersion{"v1","V2","v2"}).get<IdMap>();
    check(ids.at("v1")=="v2" && run(p,ListVersions{"m"}).get<Rows>().items.size()==2,"versions");
    run(p,SelectVersion{"m","V2"});
    check(node(p,"use").attrs.at("name")=="V2" && run(p,GetInterface{"m"}).get<vector<Node>>()[0].id=="width" &&
          p.checkSyntax().ok(),"version switch");
    auto rev = p.revision();
    SetAttribute change{"width","default","32"};
    MoveNode bad{"v2","v2"};
    vector<OperationResult> results;
    DuplicateVersion duplicate{"v2","V3","v3"};
    check(p.applyBatch(rev,{&change,&duplicate},results).ok() && results.size()==2 &&
          results[1].get<IdMap>().at("v2")=="v3" && results[0].revision==rev+1 && p.undo().ok(),"batch results");
    rev = p.revision();
    check(!p.applyBatch(rev,{&change,&bad},results).ok() && results.empty() && rev==p.revision() &&
          node(p,"width").attrs.at("default")=="8","atomic editor failure");
}
} // namespace
int main() try {
    browsing();
    tree();
    hardware();
    versions();
    std::cout << "VULIR editor checks passed\n";
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
