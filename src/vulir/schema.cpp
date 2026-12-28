#include "editor_internal.hpp"
#include <stdexcept>

namespace vulir {
ReadResult<vector<Node>> Project::readNodes(const vector<string> &ids) const {
    vector<Node> result;
    for (const auto &id : ids) {
        auto site = queryCache().find(document(),id);
        if (!site || site->steps.empty()) return {failure(ErrorCode::IR_NOT_FOUND,"No such node: "+id),revision()};
        result.push_back(site->node(document()));
    }
    return {{},revision(),std::move(result)};
}

ReadResult<StrictRows> Project::projectFieldsStrict(const vector<string> &ids, const vector<string> &keys) const {
    for (const auto &key : keys)
        if (std::ranges::none_of(describeKinds(),[&](const auto &k){ return k.field(key); }))
            return {failure(ErrorCode::IR_SCHEMA,"Unknown field: "+key,"/"+key),revision()};
    StrictRows rows;
    for (const auto &id : ids) {
        auto site = queryCache().find(document(),id);
        if (!site) return {failure(ErrorCode::IR_NOT_FOUND,"No such object: "+id),revision()};
        auto project = [&](const auto &object) {
            auto &row = rows.emplace_back();
            const auto &kind = describeKind(object.kind);
            for (const auto &key : keys) {
                auto &item = row[key];
                auto f = kind.field(key);
                if (!f) continue;
                item.state = FieldState::Unset;
                if (f->type=="ID[]") {
                    vector<string> children;
                    auto list = key=="decls" ? ChildList::Decls : key=="states" ? ChildList::States : ChildList::Endpoints;
                    for (const auto &n : site->children(document(),list)) children.push_back(n.id);
                    item.value = std::move(children);
                } else {
                    auto fields = editing::projectFields(object,{f->key});
                    if (!fields.empty()) item.value = std::move(fields.begin()->second);
                }
                if (item.value) item.state = FieldState::Present;
            }
        };
        if (site->steps.empty()) project(document().units[site->unit]);
        else project(site->node(document()));
    }
    return {{},revision(),std::move(rows)};
}

NodeBuilder::NodeBuilder(const Project &p) : base_(p.revision()), taken_(editing::occupiedIds(p.document())) {
    for (const auto &[id,source] : p.design().environment.sources) {
        taken_.insert(id);
        for (const auto &[key,_] : source.declarations) taken_.insert(key);
        for (const auto &[key,_] : source.code) taken_.insert(key);
    }
}
template<class Make> ReadResult<string> NodeBuilder::add(string base, string id, Make make) {
    if (id.empty()) id = editing::freshId(taken_,base);
    else if (!validId(id) || !taken_.insert(id).second)
        return {failure(ErrorCode::IR_ID,"Invalid or occupied ID: "+id),base_};
    commands_.push_back(make(id));
    return {{},base_,id};
}
ReadResult<string> NodeBuilder::addRegister(string parent, string name, string type, string id) {
    return add("register",id,[&](const string &key) {
        return std::make_unique<AddNode>(parent,Node{"register",key,{{"name",name},{"type",type}}});
    });
}
ReadResult<string> NodeBuilder::addParameter(string parent, string name, string expression, string id) {
    return add("parameter",id,[&](const string &key) {
        return std::make_unique<AddNode>(parent,Node{"parameter",key,{{"name",name},{"default",expression}}});
    });
}
ReadResult<string> NodeBuilder::addInstance(string parent, string module, string name, string id) {
    return add("instance",id,[&](const string &key){ return std::make_unique<CreateInstance>(parent,key,module,name); });
}
ReadResult<string> NodeBuilder::connect(string parent, optional<Endpoint> from, optional<Endpoint> to, string id, LocalTarget target) {
    return add("connection",id,[&](const string &key){ return std::make_unique<Connect>(parent,key,from,to,target); });
}
ReadResult<string> NodeBuilder::connectAsync(string parent, optional<AsyncRef> left, optional<AsyncRef> right, string id) {
    return add("connection",id,[&](const string &key){ return std::make_unique<ConnectAsync>(parent,key,left,right); });
}
vector<const VulOperation *> NodeBuilder::commands() const {
    vector<const VulOperation *> result;
    for (const auto &cmd : commands_) result.push_back(cmd.get());
    return result;
}
} // namespace vulir

namespace vulir {
namespace {
// Each argument is name:type[=default]. The delimiters are private to this
// table. Clients receive typed records, including explicit empty defaults.
vector<ParameterSpec> parameters(string signature) {
    vector<ParameterSpec> result;
    for (size_t start=0; start<signature.size();) {
        auto end = signature.find(',',start);
        auto arg = signature.substr(start,end-start);
        auto colon = arg.find(':'), equal = arg.find('=');
        result.push_back({arg.substr(0,colon),arg.substr(colon+1,equal-colon-1),
                          equal==string::npos ? std::nullopt : optional<string>(arg.substr(equal+1))});
        if (end==string::npos) break;
        start = end+1;
    }
    return result;
}
} // namespace
vector<OperationSpec> describeOperations() {
    auto types = editing::registeredTypes();
    std::set<std::type_index> registered(types.begin(),types.end());
#define READ(T, A, R) {typeid(T),#T,parameters(A),R,true,false}
#define WRITE(T, A, R) {typeid(T),#T,parameters(A),R,false,true}
    vector<OperationSpec> ops{
        WRITE(AddUnit,"unit:Unit,index:size_t=append,origins:Origins={}","void"),
        WRITE(AddNode,"parent_id:string,node:Node,list:ChildList=Decls,index:size_t=append","void"),
        WRITE(UpdateUnit,"value:Unit","void"), WRITE(UpdateNode,"value:Node","void"),
        READ(GetUnit,"value:string","Unit"), READ(GetNode,"value:string","Node"),
        WRITE(RemoveUnit,"value:string","void"), WRITE(RemoveNode,"value:string","void"),
        WRITE(AddImport,"value:Import","void"), WRITE(UpdateImport,"value:Import","void"),
        READ(GetImport,"value:string","Import"), WRITE(RemoveImport,"value:string","void"),
        READ(GetOrigins,"value:string","Origin[]"), WRITE(SetOrigins,"id:string,origins:Origin[]","void"),
        WRITE(SelectTop,"top:string,harness:string?=null","void"), WRITE(ClearEntry,"","void"),
        READ(GetEntry,"","Entry"), READ(GetDesign,"","Design"), READ(GetEnvironment,"","Environment"),
        WRITE(ReplaceDesign,"value:Design","void"), WRITE(SetEnvironment,"value:Environment","void"),
        READ(ListUnits,"kind:string=,fields:string[]=[]","Rows"),
        READ(ListNodes,"parentId:string=,kinds:string[]=[],fields:string[]=[],recursive:bool=false,maxDepth:size_t=append","Rows"),
        READ(GetChildren,"parentId:string=,kinds:string[]=[],fields:string[]=[],maxDepth:size_t=append","Rows"),
        READ(FindByName,"parentId:string,name:string,kinds:string[]=[],fields:string[]=[],recursive:bool=true,maxDepth:size_t=append","Rows"),
        READ(FindByKind,"parentId:string,kind:string,fields:string[]=[],recursive:bool=true,maxDepth:size_t=append","Rows"),
        READ(GetFields,"id:string,fields:string[]","Rows"), READ(GetParent,"value:string","Rows"),
        READ(GetLocation,"value:string","NodeLocation"), READ(GetNodes,"ids:string[],fields:string[]=[]","Node[]|Rows"),
        READ(ListImports,"","Rows"), READ(GetStatistics,"","Statistics"),
        WRITE(PatchNode,"id:string,set:FieldMap={},unset:string[]=[]","void"),
        WRITE(PatchUnit,"id:string,set:FieldMap={},unset:string[]=[]","void"),
        WRITE(SetAttribute,"id:string,key:string,value:FieldValue","void"),
        WRITE(UnsetAttribute,"id:string,key:string","void"),
        WRITE(SetCode,"id:string,field:string,text:string,lang:string=vulcpp","void"),
        WRITE(SetDimensions,"id:string,dims:string[]?","void"),
        WRITE(InsertField,"id:string,field:FieldRecord,index:size_t=append","void"),
        WRITE(UpdateField,"id:string,index:size_t,field:FieldRecord","void"),
        WRITE(RemoveField,"id:string,index:size_t","void"), WRITE(MoveField,"id:string,from:size_t,to:size_t","void"),
        WRITE(MoveNode,"id:string,parentId:string,where:Placement=append,list:ChildList=Decls","void"),
        WRITE(MoveUnit,"id:string,where:Placement","void"),
        WRITE(CloneNode,"id:string,newId:string=,parentId:string=,where:Placement=append,list:ChildList?=null","IdMap"),
        WRITE(CloneUnit,"id:string,newId:string=,name:string=","IdMap"),
        WRITE(InsertBefore,"anchor:string,node:Node","void"), WRITE(InsertAfter,"anchor:string,node:Node","void"),
        WRITE(ReplaceSubtree,"id:string,node:Node","void"), WRITE(WrapNodes,"ids:string[],wrapper:Node","Rows"),
        WRITE(UnwrapNode,"value:string","void"),
        READ(FindReferences,"value:string","References"), READ(GetDependencies,"value:string","References"),
        READ(GetDependents,"value:string","References"), READ(GetModuleInstances,"value:string","References"),
        READ(GetConnectionEndpoints,"value:string","References"), READ(GetRelatedConnections,"value:string","References"),
        READ(GetReferencedAssets,"scope:string=","References"), READ(GetDependencyGraph,"scope:string=","References"),
        WRITE(Connect,"parentId:string=,id:string=,from:Endpoint?,to:Endpoint?,target:LocalTarget=Infer","Rows"),
        WRITE(ConnectAsync,"parentId:string,id:string,left:AsyncRef?,right:AsyncRef?","void"),
        WRITE(Reconnect,"id:string,from:ConnectionEnd?=null,to:ConnectionEnd?=null,target:LocalTarget=Infer","void"),
        WRITE(Disconnect,"value:string","void"), WRITE(DisconnectAll,"value:string","void"),
        READ(GetConnectedPorts,"value:string","References"),
        READ(ListConnections,"parentId:string,fields:string[]=[],recursive:bool=true,maxDepth:size_t=append","Rows"),
        WRITE(ExposeChildPort,"parentId:string,id:string,endpoint:Endpoint,alias:string,queryType:string?=null,fields:Field[]=[],dims:string[]?=null","void"),
        WRITE(UnexposeChildPort,"value:string","void"),
        WRITE(CreateInstance,"parentId:string,id:string,module:string,name:string,bindings:Binding[]=[],dims:string[]?=null","void"),
        WRITE(ReplaceInstance,"id:string,module:string","void"), READ(GetBindings,"value:string","Binding[]"),
        WRITE(SetBinding,"id:string,name:string,arg:Binding","void"), WRITE(RemoveBinding,"id:string,name:string","void"),
        WRITE(ClearBindings,"value:string","void"), WRITE(SetInstanceShape,"id:string,dims:string[]?","void"),
        WRITE(SetClockConfig,"id:string,domain:string?=null,div:string?=null,phase:string?=null","void"),
        READ(ListVersions,"unitId:string,fields:string[]=[]","Rows"), WRITE(SelectVersion,"unitId:string,name:string","void"),
        WRITE(DuplicateVersion,"id:string,name:string,newId:string=","IdMap"), READ(GetInterface,"value:string","Node[]")
    };
#undef WRITE
#undef READ
    for (const auto &op : ops)
        if (!registered.erase(op.type)) throw std::logic_error("Missing or duplicate handler: "+op.name);
    for (auto type : registered) ops.push_back({type,type.name(),{},"",false,false,false});
    return ops;
}
} // namespace vulir
