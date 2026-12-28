// Model-only regression for projected reads, reversible edits and structural references.
#include "vulir/operations.hpp"
#include "vulir/draft.hpp"
#include <algorithm>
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
// A provider returns a distinguishable lookup on every successful call.
// Even an unintended refresh during a failed edit is therefore observable.
struct Workspace {
    string name;
    bool fail = false;
    int calls = 0;

    UnitLookup operator()() {
        if (fail) throw std::runtime_error("unavailable " + name);
        Unit unit{"module", name + std::to_string(++calls), name};
        return [unit, env = Environment{}](const string &) -> optional<UnitView> {
            return UnitView{unit, env};
        };
    }
};

void providerFailures() {
    Workspace a{"A"}, b{"B", true};
    Project p;
    run(p, AddUnit{{"module","m","M",{{"register","r",{{"name","reg"},{"type","bool"}}}}}});
    Environment original, edited;
    original.project_dir = "original";
    edited.project_dir = "edited";
    run(p, SetEnvironment{original});
    p.setProvider(std::ref(a));
    p.clearHistory();

    auto reject = [&](auto action, Workspace &broken) {
        auto old = p.readRevision();
        auto saved = run(p, GetUnit{"m"}).get<Unit>();
        auto id = p.lookup()("Mod")->unit.id;
        const bool undo = p.canUndo(), redo = p.canRedo();
        broken.fail = true;
        auto error = action();
        check(error.code == ErrorCode::IR_PROVIDER && error.number() == 23 &&
              string(error.name()) == "IR_PROVIDER" && error.phase == Phase::Operation, "provider diagnostic");
        check(p.lookup()("Mod")->unit.id == id && p.canUndo() == undo && p.canRedo() == redo,
              "failure refreshed lookup or changed history");
        broken.fail = false;
        auto current = p.readRevision();
        auto after = run(p, GetUnit{"m"}).get<Unit>();
        check(old.number == current.number && old.generation == current.generation &&
              old.lookup("Mod")->unit.name == current.lookup("Mod")->unit.name &&
              old.design.environment.project_dir == current.design.environment.project_dir &&
              saved.decls.size() == after.decls.size() && saved.decls[0].attrs == after.decls[0].attrs &&
              saved.decls.back().id == after.decls.back().id, "failed operation changed project");
    };

    reject([&] { return p.trySetProvider(std::ref(b)); }, b);
    bool threw = false;
    try {
        p.setProvider([]() -> UnitLookup { throw 42; });
    } catch (int e) { threw = e == 42; }
    check(threw && p.trySetProvider([]() -> UnitLookup { throw 42; }).code == ErrorCode::IR_PROVIDER &&
          p.readRevision().lookup("Mod")->unit.name == "A", "legacy setter failure installed provider");
    PatchNode patch{"r", {{"attrs.type","Int<8>"}}};
    AddNode add{"m", {"wire","w",{{"name","flag"},{"type","bool"}}}};
    SetEnvironment set{edited};
    auto change = [&] {
        vector<OperationResult> results;
        auto status = p.applyBatch(p.revision(), {&patch,&add,&set}, results);
        check(results.size() == (status.ok() ? 3 : 0), "partial batch results");
        return status;
    };
    reject([&] { return p.execute(patch).status; }, a);
    reject(change, a);
    auto before = p.readRevision();
    check(change().ok(), "retry write");
    auto verify = [&](bool applied, uint64_t steps) {
        auto r = p.readRevision();
        check(r.number == before.number + steps && r.generation == before.generation + steps &&
              p.canUndo() == applied && p.canRedo() != applied &&
              node(p,"r").attrs.at("type") == (applied ? "Int<8>" : "bool") &&
              p.execute(GetNode{"w"}).ok() == applied &&
              r.design.environment.project_dir == (applied ? "edited" : "original"), "retry did not apply exactly once");
    };
    verify(true, 1);
    reject([&] { return p.undo(); }, a);
    check(p.undo().ok(), "retry undo");
    verify(false, 2);
    reject([&] { return p.trySetProvider(std::ref(b)); }, b);
    reject([&] { return p.redo(); }, a);
    check(p.redo().ok(), "retry redo");
    verify(true, 3);
    run(p, RemoveNode{"w"});
    reject([&] { return p.undo(); }, a);
    check(p.undo().ok() && node(p,"w").kind == "wire", "retry removal undo");
    reject([&] { return p.redo(); }, a);
    check(p.redo().ok() && !p.execute(GetNode{"w"}).ok(), "retry removal redo");
    check(p.undo().ok() && p.trySetProvider(std::ref(b)).ok() && !p.canRedo() && p.canUndo(),
          "provider switch should clear only redo");
}

void providerCopyFailures() {
    struct Factory {
        Workspace &workspace;
        bool &broken;
        Factory(Workspace &w, bool &b) : workspace(w), broken(b) {}
        Factory(const Factory &other) : Factory(other.workspace, other.broken) {
            if (broken) throw std::runtime_error("factory copy failed");
        }
        UnitLookup operator()() const { return workspace(); }
    };
    bool broken = false;
    Workspace a{"A"};
    Project p;
    p.setProvider(Factory{a, broken});
    run(p, AddUnit{{"module","m","M"}});
    auto id = p.lookup()("M")->unit.id;
    auto rev = p.revision();
    LookupFactory candidate=Factory{a,broken};
    broken = true;
    check(p.trySetProvider(candidate).code==ErrorCode::IR_PROVIDER && p.lookup()("M")->unit.id==id &&
          p.revision()==rev && p.canUndo() && !p.canRedo(),"copy during provider installation");
    check(p.execute(RemoveUnit{"m"}).status.code == ErrorCode::IR_PROVIDER &&
          p.undo().code == ErrorCode::IR_PROVIDER && p.lookup()("M")->unit.id == id &&
          p.revision() == rev && p.canUndo() && !p.canRedo() && p.document().units.size() == 1,
          "factory copy failure changed project");
    // Replacement can detach even a factory that can no longer be copied.
    run(p, ReplaceDesign{{}});
    check(!p.lookup() && p.undo().code == ErrorCode::IR_PROVIDER &&
          p.document().units.empty() && !p.canRedo(), "failed to prepare saved provider");
    broken = false;
    check(p.undo().ok() && p.lookup()("M")->unit.name == "A" && p.undo().ok() &&
          p.document().units.empty() && !p.canUndo(), "retry after copy failure");
    check(p.trySetProvider(candidate).ok() && p.lookup() && p.trySetProvider({}).ok() && !p.lookup(),
          "retry provider install and detach");
}

void providerHistory() {
    Workspace a{"A"}, b{"B"};
    Project p;
    auto bound = [&](const string &name) {
        return p.lookup() && p.lookup()("Mod")->unit.name == name;
    };
    p.setProvider(std::ref(a));
    run(p, AddUnit{{"module","m","M"}});
    auto before = p.readRevision();
    check(p.trySetProvider(std::ref(b)).ok() && p.revision() == before.number + 1 &&
          p.readRevision().generation == before.generation + 1 && bound("B"), "switch provider");
    a.fail = true;
    check(p.undo().ok() && bound("B") && p.document().units.empty() &&
          p.redo().ok() && bound("B") && p.document().units.size() == 1, "ordinary edit restored stale provider");
    a.fail = false;
    p.setProvider(std::ref(a));
    for (bool batch : {false, true}) {
        ReplaceDesign clear{{}};
        if (batch) {
            AddUnit add{{"module","temporary","Temporary"}};
            check(p.applyBatch(p.revision(), {&clear,&add,&clear}).ok(), "replace batch");
        } else {
            run(p, clear);
        }
        check(!p.lookup() && p.document().units.empty(), "replace must unbind");
        p.setProvider(std::ref(b));
        auto rev = p.revision();
        a.fail = true;
        check(p.undo().code == ErrorCode::IR_PROVIDER && bound("B") && p.document().units.empty() &&
              p.revision() == rev && !p.canRedo(), "failed boundary undo");
        a.fail = false;
        check(p.undo().ok() && bound("A") && p.document().units.at(0).id == "m", "restore A");
        b.fail = true;
        check(p.redo().code == ErrorCode::IR_PROVIDER && bound("A") && p.document().units.size() == 1 &&
              p.revision() == rev + 1 && p.canRedo(), "failed boundary redo");
        b.fail = false;
        check(p.redo().ok() && bound("B") && p.document().units.empty() &&
              p.undo().ok() && bound("A"), "restore B and A");
    }
    check(p.trySetProvider({}).ok() && !p.lookup() && !p.canRedo(), "explicit unbind");
}

void schemaAndBuilders() {
    size_t units=0;
    std::set<string> names;
    for (const auto &kind : describeKinds()) {
        check(names.insert(kind.name).second && kind.field("id") && !kind.field("id")->writable,"duplicate kind");
        if (kind.unit) { ++units; continue; }
        auto &shape = byName(kind.name);
        check(shape.scopes == kind.scopes,"scope mismatch");
        for (const auto &key : shape.required) {
            auto field = kind.field("attrs."+key);
            check(field && field->formatRequired && kind.field(key)==field && field->path=="/"+key,"required field "+key);
        }
        for (const auto &key : shape.optional)
            check(kind.field(key) && !kind.field(key)->formatRequired,"optional field "+key);
    }
    check(units==4 && names.size()==61,"schema size");
    names.clear();
    for (const auto &op : describeOperations()) {
        if (!op.described) continue;
        check(names.insert(op.name).second && op.batchable!=op.readOnly && !op.result.empty(),"command "+op.name);
        if (op.type==typeid(WrapNodes) || op.type==typeid(Connect))
            check(op.result=="Rows","missing generated ID result "+op.name);
        for (const auto &param : op.parameters) check(!param.name.empty() && !param.type.empty(),"parameter");
    }
    check(names.size()==80,"built-in command count "+std::to_string(names.size()));
    check(describeKind("rom").field("init")->type=="AssetSlot" && describeKind("wire").field("init")->type=="Code",
          "initializer field types");

    Project p;
    Node port{"request","port",{{"name","req"}}};
    port.handshake = false;
    Node wire{"wire","wire",{{"name","w"},{"type","bool"}}};
    wire.init = Code{""};
    run(p,AddUnit{{"module","m","M",{port,wire}}});
    Environment env;
    env.sources["m"].code["instance.copy1"] = {};
    run(p,SetEnvironment{env});
    NodeBuilder b(p);
    auto reg = b.addRegister("m","r","Int<W>","r");
    auto param = b.addParameter("m","W","0");
    auto inst = b.addInstance("m","Child","c");
    auto tx = b.connect("m",ChildPort("c","out"),LocalPort("req"));
    auto async = b.connectAsync("m",AsyncPort(ChildPort("c","q")),QueueEnd("fifo","enq"));
    check(reg.ok() && param.ok() && inst.ok() && tx.ok() && async.ok() &&
          *inst.value!="instance.copy1" && tx.value!=async.value,"reserved ids");
    for (const auto &bad : {string("m"),*tx.value,string(129,'x')})
        check(b.addRegister("m","other","bool",bad).status.code==ErrorCode::IR_ID,"collision");
    check(p.applyBatch(b.baseRevision(),b.commands()).ok(),"builder batch");
    auto ids = vector<string>{*inst.value,*tx.value,*async.value,*inst.value};
    auto result = p.readNodes(ids);
    check(result.ok() && result.revision==p.revision() && result.value->size()==4,"typed read");
    check(p.undo().ok() && !p.readNodes(ids).value && p.redo().ok(),"builder history");
    for (size_t i=0;i<ids.size();++i) check(p.readNodes(ids).value->at(i).id==ids[i],"read order after redo");
    auto typo = p.projectFieldsStrict(ids,{"moduel"});
    check(typo.status.code==ErrorCode::IR_SCHEMA && !typo.value &&
          run(p,GetFields{ids[0],{"moduel"}}).get<Rows>().items[0].empty(),"strict and permissive keys");
    run(p,SetDimensions{"port",vector<string>{}});
    auto fields = p.projectFieldsStrict({"r","port","wire",*param.value,"port"},
                                       {"type","dims","handshake","init","default"});
    const auto &rows = fields.value.value();
    check(rows.size()==5 && rows[0].at("dims").state==FieldState::Unset &&
          rows[2].at("dims").state==FieldState::NotApplicable &&
          rows[1].at("dims").state==FieldState::Present &&
          std::get<vector<string>>(*rows[1].at("dims").value).empty() &&
          !std::get<bool>(*rows[4].at("handshake").value) &&
          std::get<Code>(*rows[2].at("init").value).text.empty() &&
          std::get<string>(*rows[3].at("default").value)=="0","strict values");
}

void publicFailureFields() {
    Project p;
    const auto rev=p.revision();
    const auto specs=describeOperations();
    auto rejected=[&](const VulOperation &op,const string &field) {
        auto result=p.applyBatchDetailed(rev,{&op});
        auto spec=std::ranges::find(specs,std::type_index(typeid(op)),&OperationSpec::type);
        check(!result.ok() && result.opIndex==0 && result.target=="missing" &&
              result.status.field==field && result.field==field && spec!=specs.end() &&
              std::ranges::find(spec->parameters,result.field,&ParameterSpec::name)!=spec->parameters.end() &&
              p.revision()==rev && p.document().units.empty() && !p.canUndo() && !p.canRedo(),
              "expected public field "+field+", got "+result.field);
    };
    rejected(CreateInstance{"missing","child","Leaf","x"},"parentId");
    rejected(ConnectAsync{"missing","wire",AsyncPort(ChildPort("x","out")),QueueEnd("q","deq")},"parentId");
    rejected(ExposeChildPort{"missing","use",ChildPort("x","target"),"alias"},"parentId");
    rejected(InsertBefore{"missing",{"tick","t"}},"anchor");
    rejected(InsertAfter{"missing",{"tick","t"}},"anchor");
    rejected(AddNode{"missing",{"tick","t"}},"parent_id");
}

void reviewCases() {
    Project p;
    Node option{"option_parameter","o",{{"name","Color"},{"default","Red"}}};
    option.items={"Red","Blue"};
    Node rom{"rom","r",{{"name","table"},{"size","2"},{"data_width","8"},{"init","slot"}}};
    run(p,AddImport{{"asset","slot"}});
    run(p,AddUnit{{"module","m","Other",{rom,option,{"wire","w",{{"name","w"},{"type","bool"}}}}}});
    run(p,CreateInstance{"m","x","Leaf","x"});
    p.clearHistory();
    auto rev=p.revision();
    check(p.execute(SetCode{"r","init","return 42;"}).status.code==ErrorCode::IR_SCHEMA &&
          !node(p,"r").init && p.revision()==rev && !p.canUndo(),"ROM accepts Code via read alias");
    check(p.execute(UnsetAttribute{"r","init"}).status.code==ErrorCode::IR_SCHEMA &&
          p.revision()==rev && !p.canUndo(),"ROM slot is required");
    auto invalid=p.document();
    invalid.units[0].decls[0].init=Code{"return 42;"};
    check(!checkFormat(invalid).ok() && !checkSyntax(invalid).ok() && !encodeDraft(invalid).ok(),"ROM storage");
    auto rejected = [&](const VulOperation &op,const string &target,const string &field) {
        auto failed=p.applyBatchDetailed(rev,{&op});
        check(!failed.ok() && failed.opIndex==0 && failed.target==target && failed.field==field &&
              p.revision()==rev && !p.canUndo(),"batch failure "+target+" "+field+" got "+failed.target+" "+failed.field);
    };
    rejected(RemoveBinding{"x","absent"},"x","name");
    rejected(MoveNode{"x","m",99},"x","where.index");
    rejected(MoveUnit{"m",99},"m","where.index");
    rejected(AddNode{"m",{"tick","t"},ChildList::States},"m","list");
    rejected(PatchNode{"x",{{"attrs.name","ok"},{"dims",true}}},"x","dims");
    run(p,SetCode{"w","init",""});
    check(node(p,"w").init && node(p,"w").init->text.empty(),"wire lost empty initializer");
    auto doc=p.document();
    doc.entry=Entry{"Missing"};
    run(p,ReplaceDesign{Design{doc}});
    p.clearHistory();
    rev=p.revision();
    for (auto plan : {p.planRename("x","Red"),p.planRename("m","Missing")})
        check(!plan.blockers().empty() && !p.commit(plan).ok() && !p.commit(plan,Coverage::LoadedStructureOnly).ok()
              && p.revision()==rev && !p.canUndo() && !p.canRedo(),"captured option or entry");
}

void detailedBatches() {
    Project p;
    run(p,AddUnit{{"module","m","M",{{"register","r",{{"name","r"},{"type","bool"}}}}}});
    p.clearHistory();
    const auto rev = p.revision();
    SetAttribute set{"r","type","Int<8>"}, missing{"missing","type","bool"};
    auto result = p.applyBatchDetailed(rev,{&set,&missing});
    check(!result.ok() && result.opIndex==1 && result.target=="missing" && result.field=="attrs.type" &&
          result.stage==FailureStage::Operation && result.changes.empty() && result.results.empty() &&
          !p.canUndo() && node(p,"r").attrs.at("type")=="bool","failure detail");
    UnsetAttribute malformed{"r","type"};
    result = p.applyBatchDetailed(rev,{&malformed});
    check(!result.ok() && !result.opIndex && result.stage==FailureStage::Format &&
          result.status.path=="/units/0/decls/0/type" && result.results.empty(),"format detail");
    GetDesign query;
    check(!p.applyBatchDetailed(rev,{&query}).ok() && p.applyBatchDetailed(rev,{}).ok() &&
          p.revision()==rev && !p.canUndo() && p.applyBatchDetailed(0,{}).status.code==ErrorCode::IR_STALE &&
          p.applyBatch(0,{}).code==ErrorCode::IR_BIND,"batch revision");
    NodeBuilder b(p);
    for (int i=0;i<1000;++i)
        check(b.addRegister("m","r"+std::to_string(i),"bool","n"+std::to_string(i)).ok(),"batch build");
    auto checks = p.formatChecks();
    result = p.applyBatchDetailed(rev,b.commands());
    check(result.ok() && result.changes.added.size()==1000 && result.changes.modified==vector<string>{"m"} &&
          result.results.size()==1000 && result.results.front().revision==rev+1 &&
          p.formatChecks()==checks+1,"single format check");
    check(p.undoDetailed().changes.removed==result.changes.added &&
          p.redoDetailed().changes.added==result.changes.added,"inverse change list");
    CloneNode clone{"r","copy"};
    MoveNode move{"r","m",1};
    result=p.applyBatchDetailed(p.revision(),{&clone,&move});
    check(result.ok() && result.results.at(0).get<IdMap>().at("r")=="copy" &&
          result.changes.moved.size()==2 && result.changes.added==vector<string>{"copy"},"moves and clone ids");
    auto back=p.undoDetailed();
    check(back.changes.moved.at(0).before==result.changes.moved.at(0).after &&
          back.changes.moved.at(0).after==result.changes.moved.at(0).before,"undo locations");
}

void renamePlans() {
    Project p;
    run(p,AddUnit{{"module","target","Target"}});
    run(p,AddUnit{{"module","top","Top",{
        {"module_alias","a",{{"name","A"},{"module","Target"}}},
        {"module_alias","b",{{"name","B"},{"module","A"}}}
    }}});
    run(p,SelectTop{"Target"});
    run(p,CreateInstance{"top","c","B","c"});
    run(p,CreateInstance{"top","d","Target","d"});
    run(p,Connect{"top","tx",ChildPort("c","out",{"i"}),ChildPort("c","in",{"j"})});
    run(p,ConnectAsync{"top","q",AsyncPort(ChildPort("c","send")),QueueEnd("fifo","enq")});
    run(p,ExposeChildPort{"top","e",ChildPort("c","query"),"peek","bool"});
    run(p,Connect{"top","partial",ChildPort("c","out"),{}});
    Node tick{"tick","t"};
    tick.body = Code{"c.query();"};
    run(p,AddNode{"top",tick});
    p.clearHistory();
    auto plan = p.planRename("c","sink");
    check(!plan.gaps().empty() && plan.blockers().empty() && plan.changes().size()==6 &&
          !p.commit(plan).ok() && !p.canUndo(),"coverage gate");
    constexpr auto loaded = Coverage::LoadedStructureOnly;
    Project other;
    check(other.commit(plan,loaded).status.code==ErrorCode::IR_STALE,"foreign plan");
    check(p.commit(plan,loaded).ok() && p.commit(plan,loaded).status.code==ErrorCode::IR_STALE,"commit once");
    auto tx = node(p,"tx");
    check(tx.from->child->name=="sink" && tx.to->child->name=="sink" &&
          tx.from->child->indices==vector<string>{"i"} && tx.to->child->indices==vector<string>{"j"} &&
          node(p,"q").left->child->name=="sink" && node(p,"e").child->name=="sink" &&
          !node(p,"partial").to && node(p,"t").body->text=="c.query();","preserve endpoint and code");
    check(p.undo().ok() && !p.canUndo() && !p.commit(p.planRename("c","d"),loaded).ok() &&
          !p.commit(p.planRename("c","invalid name"),loaded).ok(),"conflicting name");
    auto rev=p.revision();
    check(p.commit(p.planRename("c","c")).ok() && rev==p.revision(),"empty rename");
    check(!p.commit(p.planRename("target","A"),loaded).ok(),"alias capture");
    auto module = p.planRename("target","Renamed");
    check(p.commit(module,loaded).ok() && p.document().entry->top=="Renamed" &&
          node(p,"a").attrs.at("module")=="Renamed" && node(p,"b").attrs.at("module")=="A" &&
          node(p,"c").attrs.at("module")=="B" && node(p,"d").attrs.at("module")=="Renamed","indirect alias");
    check(p.undo().ok() && p.document().entry->top=="Target","module undo");
    run(p,WrapNodes{{"c"},When("ENABLE","cond")});
    check(!p.commit(p.planRename("c","other"),loaded).ok(),"conditional reference");
    run(p,SetAttribute{"a","module","B"});
    check(!p.commit(p.planRename("target","Other"),loaded).ok(),"alias cycle");

    Project scoped;
    Node v1{"version","v1",{{"name","V1"}}}, v2{"version","v2",{{"name","V2"}}};
    v1.decls={{"instance","first",{{"name","x"},{"module","Child"}}}};
    v2.decls={{"instance","second",{{"name","x"},{"module","Child"}}}};
    run(scoped,AddUnit{{"module","root","Root",{v1,v2}}});
    run(scoped,Connect{"root","ambiguous",ChildPort("x","out"),ChildPort("x","in")});
    check(!scoped.commit(scoped.planRename("first","y"),loaded).ok(),"version ambiguity");
    Project capture;
    run(capture,AddUnit{{"module","root","Root"}});
    run(capture,AddUnit{{"module","child","Child",{
        {"request","out",{{"name","out"}}},{"service","in",{{"name","in"}}}}}});
    run(capture,CreateInstance{"root","obj","Child","x"});
    run(capture,Connect{"root","link",ChildPort("x","out"),ChildPort("x","in")});
    check(capture.commit(capture.planRename("obj","z")).ok(),"complete rename");
    run(capture,Connect{"root","unresolved",ChildPort("y","out"),{}});
    check(!capture.commit(capture.planRename("obj","y"),loaded).ok(),"unresolved name capture");
}

void diagnosticList() {
    Project p;
    run(p,AddUnit{{"module","m","M",{{"tick","a"},{"helper","b"}}}});
    auto all = p.checkAll(CheckLevel::Syntax,2);
    auto first = p.checkSyntax();
    auto limited = p.checkAll(CheckLevel::Syntax,1);
    check(!all.truncated && all.diagnostics.size()==2 && limited.truncated && limited.diagnostics.size()==1 &&
          all.diagnostics[0].node_id=="a" && all.diagnostics[1].node_id=="b" &&
          first.code==limited.diagnostics[0].code && first.path==limited.diagnostics[0].path &&
          first.message==all.diagnostics[0].message && all.diagnostics[1].path=="/units/0/decls/1/body",
          "collect independent errors");
    auto invalid=p.document();
    invalid.units[0].decls.resize(1);
    invalid.origins["missing"]={{"text","file",{},{}}};
    auto both=checkAll(invalid,CheckLevel::Syntax,2);
    check(both.diagnostics.size()==2 && both.diagnostics[0].node_id=="a" &&
          both.diagnostics[1].path=="/origins/missing" && checkAll(invalid,CheckLevel::Syntax,1).truncated,
          "unrelated syntax error hid dangling origin");
    invalid=p.document();
    invalid.origins["a"]={{"text","a",{-1,0},{}}};
    invalid.origins["b"]={{"text","b",{0,-1},{}}};
    auto independent=checkAll(invalid,CheckLevel::Syntax,4);
    check(independent.diagnostics.size()==4 && independent.diagnostics[2].path=="/origins/a/0/start/line" &&
          independent.diagnostics[3].path=="/origins/b/0/start/column","independent origins");
    check(p.checkAll(CheckLevel::Format,1).diagnostics.empty() &&
          p.checkAll(CheckLevel::Syntax,0).diagnostics.at(0).code==ErrorCode::IR_SCHEMA,"diagnostic limits");
}

void drafts() {
    auto empty=encodeDraft({});
    check(empty.ok() && decodeDraft(*empty.value).value->units.empty(),"empty draft");
    Document doc;
    Node branch=When("false","w");
    Node wire{"wire","wire",{{"name","q"},{"type","bool"}}};
    wire.init=Code{""};
    Node reg{"register","r",{{"name","r"},{"type","Int<W>"}}};
    reg.dims=vector<string>{};
    branch.decls={wire,reg,{"connect","c",{{"mode","cr_cs"}}},
        {"rom","rom",{{"name","data"},{"size","2"},{"data_width","8"},{"init","table"}}}};
    doc.units={{"module","m","M",{branch}}};
    doc.imports={{"asset","table"}};
    doc.origins["r"]={{"text","计🙂.vul",{1,2},{1,7}}};
    Project p;
    Design source{doc};
    source.environment.project_dir="/not/in/draft";
    run(p,ReplaceDesign{source});
    p.setProvider([]() -> UnitLookup { return {}; });
    auto rev=p.revision();
    auto bytes=encodeDraft(p.document());
    check(bytes.ok() && bytes.value->find("not/in/draft")==string::npos,"draft environment");
    auto decoded=decodeDraft(*bytes.value);
    check(decoded.ok() && !decoded.value->entry && decoded.value->origins==doc.origins &&
          encodeDraft(*decoded.value).value==bytes.value && !checkSyntax(*decoded.value).ok(),"draft roundtrip");
    const auto &children=decoded.value->units[0].decls[0].decls;
    check(children[0].init && children[0].init->text.empty() && children[1].dims && children[1].dims->empty() &&
          !children[2].to && children[3].attrs.at("init")=="table","draft optional presence");
    auto corrupt = [&](string key,string replacement,string expected) {
        string damaged=*bytes.value;
        damaged.replace(damaged.find(key),key.size(),replacement);
        auto result=decodeDraft(damaged);
        check(!result.value && !result.ok() && result.status.path.ends_with(expected),"bad draft "+result.status.path);
    };
    corrupt("\"version\":2","\"version\":3","/version");
    corrupt("\"type\":\"bool\"","\"type\":42","/attrs/type");
    corrupt("\"id\":\"r\"","\"id\":\"wire\"","/id");
    corrupt("\"type\":\"bool\"","\"type\":\"bool\",\"type\":\"bool\"","/attrs/type");
    corrupt("\"dims\":[]","\"dims\":[],\"bad\":1","/bad");
    check(!decodeDraft("{").ok() && p.revision()==rev && p.design().environment.project_dir=="/not/in/draft",
          "corrupt import changed project");
    check(!decodeDraft(*bytes.value+string("\0junk",5)).ok(),"trailing NUL");
    corrupt(R"("name":"q")",R"("name":"9")","/document/units/0/decls/0/decls/0/attrs/name");
    auto escaped=*bytes.value;
    escaped.replace(escaped.find(R"("name":"q")"),10,R"("name":"\u0071")");
    auto restored=decodeDraft(escaped);
    check(restored.ok() && encodeDraft(*restored.value).value==bytes.value,"valid JSON escape");
    auto duplicate=*bytes.value;
    duplicate.replace(duplicate.find(R"("id":"r")"),8,R"("id":"wire")");
    auto error=decodeDraft(duplicate).status;
    check(error.path=="/document/units/0/decls/0/decls/1/id" &&
          error.related==vector<string>{"/document/units/0/decls/0/decls/0/id"},"draft related paths");
    Node enumeration{"enum","e",{{"name","Color"}}};
    enumeration.enum_items={{"Black",{}}};
    doc.units.push_back({"header","header","",{enumeration},{"dep"}});
    bytes=encodeDraft(doc);
    check(bytes.ok(),"enum draft");
    corrupt(R"("name":"Black")",R"("name":"0")","/document/units/1/decls/0/enum_items/0/name");
    corrupt(R"("dependencies":["dep"])",R"("dependencies":["!"])","/document/units/1/dependencies/0");
    corrupt(R"("name":"Black")",R"("name":"\u0000")","/enum_items/0/name");
    doc.units.pop_back();
    doc.entry=Entry{"M"};
    check(decodeDraft(*encodeDraft(doc).value).value->entry==doc.entry,"draft entry");
}

void codeEdits() {
    Project p;
    run(p,AddUnit{{"module","m","M",{{"tick","t"}}}});
    p.clearHistory();
    auto verify = [&](const VulOperation &op, const string &expected) {
        run(p,op);
        auto fields = run(p,GetFields{"t",{"body"}}).get<Rows>();
        check(std::get<Code>(fields.items.at(0).at("body")) == Code{expected}, "projected code");
        check(p.undo().ok() && !node(p,"t").body && p.redo().ok() &&
              node(p,"t").body == Code{expected} && p.undo().ok(), "unnormalized history");
    };
    for (const auto &[encoded, plain] : std::map<string,string>{
             {"",""}, {"YWJj","abc"}, {"WVdKag==","YWJj"},
             {"YXV0byB4ID0gMTsKcmV0dXJuIHg7Cg==","auto x = 1;\nreturn x;\n"}}) {
        verify(SetCode{"t","body",encoded,"vulcppb64"}, plain);
        verify(PatchNode{"t",{{"body",Code{encoded,"vulcppb64"}}}}, plain);
    }
    verify(SetCode{"t","body","YWJj"}, "YWJj");
    const auto before = p.document();
    const auto rev = p.revision();
    SetCode first{"t","body","YWJj","vulcppb64"};
    for (const auto &bad : vector<Code>{{"AA==","vulcppb64"}, {"Zh==","vulcppb64"},
                                        {"abc","Vulcpp"}, {string("a\0b",3)}, {"\xff"}}) {
        PatchNode patch{"t",{{"body",bad}}};
        SetCode set{"t","body",bad.text,bad.lang};
        for (const auto *op : vector<const VulOperation *>{&patch,&set}) {
            auto failed = p.applyBatchDetailed(rev,{&first,op});
            const auto path = bad.lang == "Vulcpp" ? "/units/0/decls/0/body/lang" : "/units/0/decls/0/body/text";
            check(failed.status.code == ErrorCode::IR_JSON && failed.status.path == path &&
                  failed.opIndex == 1 && failed.target == "t" && failed.field == "body" &&
                  failed.results.empty() && failed.changes.empty(), "code failure " + failed.status.path);
            check(p.revision() == rev && p.document() == before && !p.canUndo() && p.canRedo(), "code rollback");
        }
    }
    check(p.redo().ok() && node(p,"t").body == Code{"YWJj"}, "failed edit lost redo");
    auto invalid = before;
    invalid.units[0].decls[0].body = Code{"YWJj","vulcppb64"};
    check(!checkFormat(invalid).ok() && !encodeDraft(invalid).ok(), "unnormalized model");
}

void explicitLoading() {
    Project p;
    Design initial;
    initial.document.units={{"module","unit","Root",{{"tick","n"}}}};
    initial.document.entry=Entry{"Root"};
    initial.document.imports={{"asset","image"}};
    initial.environment.project_dir="root";
    initial.environment.assets["image"]="original";
    run(p,ReplaceDesign{initial});
    p.clearHistory();
    int reads=0;
    Design buffer;
    p.setProvider([&]() -> UnitLookup {
        return [&](const string &name) -> optional<UnitView> {
            ++reads;
            if (name=="Missing") return {};
            if (name=="Throw") throw std::runtime_error("broken provider");
            buffer={};
            buffer.document.units={{"module","unit",name,{{"rom","n",
                {{"name","table"},{"data_width","8"},{"size","1"},{"init","image"}}}}},
                {"module","unused","Unused"}};
            buffer.document.imports={{"asset","image"}};
            buffer.document.origins["n"]={{"graph","board",{},{},name}};
            buffer.environment.sources["unit"].declarations["n"]={2,3};
            buffer.environment.sources["unit"].code["n"]={{3,4}};
            buffer.environment.assets["image"]=name+".hex";
            buffer.environment.discover["image"]=name+".hex";
            return UnitView{buffer.document.units.front(),buffer.environment,&buffer.document};
        };
    });
    auto rev=p.revision();
    for (auto names : {vector<string>{"Left","Missing"},vector<string>{"Right","Throw"},
                       vector<string>{"Root"},vector<string>{"A","A"}}) {
        auto blocked=p.planLoadUnits(names);
        check(!blocked.blockers().empty() && blocked.loadedUnits().empty() && !p.commit(blocked).ok() &&
              !p.canUndo() && rev==p.revision(),"partial load");
    }
    auto plan=p.planLoadUnits({"Left","Right"});
    auto count=reads;
    buffer={};
    check(plan.blockers().empty() && plan.loadedUnits().size()==2 && p.commit(plan).ok() && count==reads &&
          p.document().units.size()==3 && p.document().entry==initial.document.entry &&
          p.design().environment.project_dir=="root","owned load");
    for (const auto &item : plan.loadedUnits()) {
        const auto &uid=item.ids.at("unit"), &nid=item.ids.at("n"), &slot=item.slots.at("image");
        auto &env=p.design().environment;
        check(uid!="unit" && nid!="n" && slot!="image" && node(p,nid).attrs.at("init")==slot &&
              p.document().origins.at(nid)[0].object==item.module &&
              env.sources.at(uid).declarations.contains(nid) && env.sources.at(uid).code.contains(nid) &&
              env.assets.at(slot)==item.module+".hex" && env.discover.at(slot)==item.module+".hex","load mappings");
    }
    check(p.undo().ok() && p.document().units.size()==1 && p.design().environment==initial.environment &&
          p.lookup() && p.redo().ok() && reads==count,"load undo and redo");
}

void cachedQueries() {
    Project p;
    run(p,AddUnit{{"module","top","Top",{
        {"instance","a",{{"name","a"},{"module","Leaf"}}},
        {"instance","b",{{"name","b"},{"module","Leaf"}}}
    }}});
    auto verify = [&](size_t builds,size_t count) {
        Project fresh;
        run(fresh,ReplaceDesign{p.design()});
        auto expected=run(fresh,FindReferences{"a"}).get<References>();
        for (int i=0;i<100;++i) {
            auto result=run(p,FindReferences{"a"}).get<References>();
            check(result.ids==expected.ids && result.ids.size()==count && result.complete==expected.complete &&
                  result.edges.size()==expected.edges.size() && result.issues.size()==expected.issues.size(),
                  "stale references");
            check(p.readNodes({"b"}).value->front().attrs==node(p,"b").attrs,"stale location");
        }
        auto stats=p.editorStats();
        check(stats.graphBuilds==builds && stats.positionBuilds==builds,"query index not shared");
    };
    verify(1,0);
    check(!p.execute(RemoveNode{"absent"}).ok(),"missing removal");
    verify(1,0);
    Connect wire{"top","wire",ChildPort("a","out"),ChildPort("b","in")};
    run(p,wire);
    verify(2,1);
    check(p.undo().ok(),"cache undo");
    verify(3,0);
    check(p.redo().ok(),"cache redo");
    verify(4,1);
    p.setProvider({});
    verify(5,1);
    run(p,Disconnect{"wire"});
    verify(6,0);
    DisconnectAll clear{"a"};
    auto copies=p.editorStats().workingCopies;
    auto result=p.applyBatchDetailed(p.revision(),{&wire,&clear});
    check(result.ok() && result.changes.empty() && p.editorStats().workingCopies==copies+1,"batch query isolation");
    verify(7,0);
    p.setLookup([](const string &name) -> optional<UnitView> {
        static Unit leaf{"module","leaf","Leaf"};
        static Environment env;
        if (name=="Leaf") return UnitView{leaf,env};
        return {};
    });
    verify(8,0);
    auto plan=p.planLoadUnits({"Leaf"});
    check(p.commit(plan).ok(),"cache load");
    verify(9,0);
    check(p.undo().ok(),"cache unload");
    verify(10,0);
}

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
    schemaAndBuilders();
    providerFailures();
    providerCopyFailures();
    providerHistory();
    publicFailureFields();
    reviewCases();
    detailedBatches();
    renamePlans();
    diagnosticList();
    drafts();
    codeEdits();
    explicitLoading();
    cachedQueries();
    browsing();
    tree();
    hardware();
    versions();
    std::cout << "VULIR editor checks passed\n";
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
