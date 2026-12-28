#pragma once

#include <map>
#include <string>
#include <vector>

// Shared by the reader and regression/vulir_static/schema.cpp. The notation
// follows the wire format: optional fields end in '?', [X] is an array, and
// Map<X> is indexed by identifiers (except assets, indexed by ROM slot text).
namespace vulir::statics::records {
using std::string;
using std::vector;

struct Field {
    string name;
    string type;
    bool optional;
    Field(string key, string value) : name(std::move(key)), type(std::move(value)), optional(name.ends_with('?')) {
        if (optional) name.pop_back();
    }
};
using Fields = vector<Field>;
struct Record {
    string selector;
    std::map<string, Fields> branches;
};

inline const std::map<string, vector<string>> choices = {
    {"Format", {"VULIR-Static"}}, {"Dialect", {"vulcpp-0.1"}}, {"Route", {"sim","rtl","circt"}},
    {"RootPath", {"top","sim/top"}}, {"Language", {"vulcpp","vulcppb64"}},
    {"BindingRole", {"parameter","derived","export"}}, {"Direction", {"arg","resp"}},
    {"State", {"committed"}}, {"RegisterRole", {"ordinary","input","output","inputValid","outputValid"}},
    {"BramMode", {"generic","1rw"}}, {"Policy", {"fifo","lru","mru"}},
    {"WireKind", {"clock","enable"}}, {"AliasKind", {"service","query"}}, {"Side", {"enq","deq"}},
    {"ActionKind", {"tick","fixedPipeline"}}, {"Phase", {"immediate","execute"}},
    {"FileRole", {"runtime","timing","lock","rom","header","cpp","sv","support"}},
    {"SignalKind", {"register","call","argument","response","return","stage"}},
    {"Comparison", {"==","!=","<","<=",">",">="}}
};

inline const std::map<string, Record> &all() {
    static const auto records = [] {
        std::map<string, Record> table;
        auto add = [&](const string &name, Fields fields) {
            table[name].branches.emplace("",std::move(fields));
        };
        auto branch = [&](const string &name, const string &tag, Fields fields, const string &selector = "kind") {
            table[name].selector = selector;
            table[name].branches.emplace(tag,std::move(fields));
        };
        add("StaticProject", {{"format","Format"},{"version","Version"},{"snapshotId","Digest"},
            {"target","Target"},{"top","I"},{"globals","Scope"},{"types","[Type]"},
            {"definitions","[Definition]"},{"instances","[Instance]"},{"clocks","[Clock]"},
            {"execution","Execution"},{"driver?","Driver"},{"inputs","Inputs"},{"files","[File]"}});
        add("Target", {{"route","Route"},{"vendor","Str"},{"family","Str"},{"release","Bool"},
            {"rootPath","RootPath"},{"journal","Bool"},{"program?","Path"},{"dialect","Dialect"},
            {"emitterABI","Version"},{"llvm","Str"},{"rtlzzABI?","Version"}});
        add("Code", {{"lang","Language"},{"text","Str"}});
        add("Block", {{"code","Code"},{"ends","[U]"}});
        add("Scope", {{"constants","Map<Number>"},{"types","[T]"},{"helpers","Block"}});
        for (auto name : {"Number","Value"}) {
            branch(name,"int", {{"value","Int64"}});
            branch(name,"bool", {{"value","Bool"}});
        }
        branch("Value","option", {{"value","Name"}});
        branch("Value","type", {{"type","T"}});
        add("Binding", {{"name","Name"},{"role","BindingRole"},{"value","Value"}});
        auto type = [&](const string &kind, Fields fields) {
            fields.insert(fields.begin(), {{"name","Str"},{"bits","P"},{"signed","Bool"}});
            branch("Type",kind,std::move(fields));
        };
        type("scalar",{});
        type("int",{});
        type("enum", {{"items","[EnumItem]"}});
        type("struct", {{"members","[Member]"}});
        type("alias", {{"base","T"},{"dims","[P]"}});
        add("EnumItem", {{"name","Name"},{"value","Int64"},{"explicit","Bool"}});
        add("Member", {{"name","Name"},{"type","T"},{"dims","[P]"},{"bitOffset","U"}});

        add("Definition", {{"module","Name"},{"bindings","[Binding]"},{"scope","Scope"},
            {"connectionConfig","Map<Int64>"},{"ports","[Port]"},{"childSlots","[ChildSlot]"},
            {"implementation","Implementation"}});
        add("ChildSlot", {{"name","Name"},{"module","Name"},{"dims","[P]"}});
        for (auto kind : {"request","service"})
            branch("Port",kind, {{"name","Name"},{"dims","[P]"},{"handshake","Bool"},{"fields","[PortField]"}});
        add("PortField", {{"role","Direction"},{"name","Name"},{"type","T"}});
        branch("Port","query", {{"name","Name"},{"result","T"},{"debug","Bool"}});
        for (auto kind : {"enq","deq"})
            branch("Port",kind, {{"name","Name"},{"element","T"},{"lanes","P"},{"localQueue?","Name"}});
        branch("Implementation","native", {{"logic","Logic"}});
        branch("Implementation","cppModel", {{"logic","Logic"},{"entry","F"},{"dependencies","Dependencies"}});
        branch("Implementation","externalSV", {{"module","Name"},{"legacy","Bool"},{"parameters","Map<Int64>"},
            {"pins","[Pin]"},{"dependencies","Dependencies"}});
        add("Dependencies", {{"calls","Map<[Name]>"},{"combinational","Map<[Name]>"},{"state?","State"}});
        branch("Pin","active", {{"physical","Name"},{"logical","Name"},{"input","Bool"},{"bits","P"},{"count","U"}});
        branch("Pin","tie", {{"physical","Name"},{"value","Bool"}});
        branch("Pin","inactive", {{"physical","Name"},{"input","Bool"},{"array","Bool"}});

        add("Logic", {{"headers","[F]"},{"objects","[Object]"},{"services","[Service]"},
            {"queries","[Query]"},{"ticks","[Tick]"},{"pipelines","[Pipeline]"}});
        add("Service", {{"port","Name"},{"priority?","S"},{"ready?","Block"},{"body","Block"}});
        add("Query", {{"port","Name"},{"body","Block"}});
        add("Tick", {{"body","Block"},{"stage?","Stage"}});
        add("Stage", {{"pipeline","Name"},{"name","Name"},{"stopSites","[U]"}});
        add("Pipeline", {{"name","Name"},{"latency","P"},{"decomp","Bool"},{"endpoints","[Name]"},
            {"body","Block"},{"requestStages","Map<P>"},{"calls","[Call]"},{"returns","[U]"}});
        add("Call", {{"port","Name"},{"coordinates?","Code"},{"slots","[U]"},{"begin","U"},
            {"argsBegin","U"},{"end","U"}});
        add("Hash", {{"type","T"},{"expr","Code"}});
        auto object = [&](const string &kind, Fields fields) {
            fields.emplace_back("name","Name");
            branch("Object",kind,std::move(fields));
        };
        object("register", {{"type","T"},{"dims","[P]"},{"ports","P"},{"role","RegisterRole"},
            {"reset?","Block"},{"tracePath?","Str"}});
        object("wire", {{"type","T"},{"init?","Block"}});
        object("bram", {{"type","T"},{"depth","P"},{"addressBits","P"},{"mode","BramMode"},
            {"readPorts","P"},{"writePorts","P"}});
        object("rom", {{"dataBits","P"},{"depth","P"},{"addressBits","P"},{"readPorts","P"},{"slot","Str"}});
        for (auto kind : {"queue","asyncQueue"})
            object(kind, {{"element","T"},{"depth","P"},{"enqWidth","P"},{"deqWidth","P"}});
        for (string kind : {"set","map","priorityQueue","priorityMap"}) {
            Fields fields = {{"key","T"},{"hash?","Hash"},{"readPorts","P"},{"writePorts","P"},{"writeFirst","Bool"}};
            if (kind == "map" || kind == "priorityMap") fields.emplace_back("value","T");
            if (kind.starts_with("priority"))
                fields.insert(fields.end(), {{"depth","P"},{"priorityBits","P"},{"minFirst","Bool"}});
            else fields.insert(fields.end(), {{"sync","Bool"},{"sets","P"},{"ways","P"},{"policy","Policy"}});
            object(kind,std::move(fields));
        }
        object("idPool", {{"size","P"},{"allocPorts","P"},{"freePorts","P"},{"roundRobin","Bool"},{"freeFirst","Bool"}});
        object("linkedList", {{"element","T"},{"depth","P"},{"headReads","U"},{"tailReads","U"},
            {"headWrites","U"},{"tailWrites","U"},{"headWriteFirst","Bool"},{"tailWriteFirst","Bool"},{"tailFirst","Bool"}});

        add("Instance", {{"definition","D"},{"clock","C"},{"clockDomain?","Name"},{"clockDiv","P"},{"clockPhase","U"},
            {"clockWires","[ClockWire]"},{"children","[Child]"},{"connections","[Connection]"},{"aliases","[Alias]"},
            {"asyncPorts","[AsyncPort]"},{"asyncRoutes","[AsyncRoute]"},{"queueClocks","[QueueClocks]"},
            {"assets","Map<F>"},{"variant","U"}});
        add("ClockWire", {{"kind","WireKind"},{"clock","C"}});
        add("Child", {{"slot","Name"},{"coord","[U]"},{"instance","I"}});
        add("Connection", {{"from","Endpoint"},{"to","Endpoint"}});
        add("Alias", {{"kind","AliasKind"},{"name","Name"},{"dims","[P]"},{"targets","[Endpoint]"}});
        add("AsyncPort", {{"port","Name"},{"forwarded","Bool"},{"callerClock","C"}});
        add("AsyncRoute", {{"from","Endpoint"},{"to","AsyncTarget"}});
        add("QueueClocks", {{"queue","Name"},{"writer","C"},{"reader","C"},{"cdc","Bool"}});
        add("Endpoint", {{"instance","I"},{"port","Name"},{"coord","[U]"}});
        branch("AsyncTarget","port", {{"port","Name"}});
        branch("AsyncTarget","queue", {{"queue","Name"},{"side","Side"}});
        branch("Clock","source", {{"name","Name"},{"inputBit","U"}});
        branch("Clock","divider", {{"parent","C"},{"divisor","P"},{"phase","U"}});

        add("Execution", {{"domains","[Domain]"},{"logicOrder","[LogicOrder]"}});
        branch("Domain","hierarchical", {{"clock","C"},{"root","I"},{"updates","[Update]"}},"mode");
        branch("Domain","flat", {{"clock","C"},{"root","I"},{"actions","[Action]"}},"mode");
        branch("Domain","hardware", {{"clock","C"},{"root","I"}},"mode");
        add("Update", {{"owner","I"},{"order","[I]"}});
        add("Action", {{"instance","I"},{"kind","ActionKind"},{"index","U"}});
        add("LogicOrder", {{"instance","I"},{"order","[LogicRef]"}});
        branch("LogicRef","service", {{"port","Name"},{"slot","U"}});
        branch("LogicRef","tick", {{"index","U"}});
        add("Driver", {{"ports","[Port]"},{"bindings","[DriverBinding]"},{"headers","[Include]"},
            {"globals","Block"},{"simulation","Block"},{"services","[DriverService]"},{"callbacks","[Callback]"}});
        add("DriverBinding", {{"port","Name"},{"coord","[U]"},{"dut","Endpoint"}});
        add("DriverService", {{"port","Name"},{"ready?","Code"},{"body","Block"}});
        add("Callback", {{"port","Name"},{"coord","[U]"},{"phase","Phase"}});
        branch("Include","system", {{"name","Path"}});
        branch("Include","file", {{"file","F"}});

        add("Inputs", {{"runtime","[F]"},{"timing?","F"},{"lock?","F"},{"units","[Unit]"},
            {"driverHeaders?","[F]"},{"trace?","Trace"}});
        add("Unit", {{"owners","[D]"},{"sources","[F]"},{"support","[F]"},{"includeDirs","[Path]"}});
        add("File", {{"path","Path"},{"role","FileRole"},{"size","UInt64"},{"digest","Digest"},{"executable","Bool"}});
        add("Trace", {{"signals","[Signal]"},{"breaks","[Break]"},{"history?","UInt64"}});
        add("Signal", {{"instance","I"},{"path","Str"},{"bits","P"},{"fixint","Bool"},{"signed","Bool"},
            {"kind","SignalKind"},{"slot","U"}});
        add("Break", {{"display","Str"},{"conditions","[Condition]"}});
        add("Condition", {{"signal","U"},{"userRef","Str"},{"runtimeName","Str"},{"comparison","Comparison"},
            {"expectedBits","Str"},{"expectedDisplay","Str"},{"signed","Bool"},{"requireSample","Bool"}});
        return table;
    }();
    return records;
}
} // namespace vulir::statics::records
