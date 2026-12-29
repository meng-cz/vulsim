#include "tree.hpp"
#include "names.hpp"

namespace vulir::statics {
namespace {
using namespace tree;
using Names = std::map<string,const Json *>;
using Slot = std::pair<string,uint32_t>;
using Endpoint = std::tuple<size_t,string,uint32_t>;

const Json &lookup(const Names &names, const string &name, std::string_view path) {
    auto it = names.find(name);
    if (it == names.end()) reject(string(path),"Unknown endpoint or slot " + name);
    return *it->second;
}

void sortedBy(const Json &items, const string &path, const string &key) {
    for (size_t i = 1; i < items.size(); ++i)
        if (items[i-1].at(key) >= items[i].at(key))
            reject(path + "/" + to_string(i) + "/" + key,"Noncanonical or duplicate name",ErrorCode::IR_ID);
}

uint32_t coordinate(const Json &ref, const Json &port, const string &path) {
    const auto &coords = ref.at("coord");
    const auto rank = port.contains("dims") ? port.at("dims").size() : 0;
    if (coords.size() != rank) reject(path + "/coord","Coordinate rank mismatch");
    uint32_t n = 0;
    for (size_t axis = 0; axis < rank; ++axis) {
        uint32_t dim = port.at("dims").at(axis), v = coords.at(axis);
        if (v >= dim) reject(path + "/coord/" + to_string(axis),"Coordinate outside declared dimension");
        n = n*dim + v; // Dimension products are checked before indexing.
    }
    return n;
}

bool compatible(const Json &a, const Json &b) {
    if (a.contains("result")) return b.contains("result") && a.at("result") == b.at("result");
    if (!a.contains("fields") || !b.contains("fields") || a.at("handshake") != b.at("handshake")) return false;
    const auto &x = a.at("fields"), &y = b.at("fields");
    return std::equal(x.begin(),x.end(),y.begin(),y.end(),[](const Json &l,const Json &r) {
        return l.at("role") == r.at("role") && l.at("type") == r.at("type");
    });
}

struct Definition {
    Names ports, slots, queues, services;
    const Json *logic = nullptr;
    bool staged = false;
};

struct Instance {
    size_t parent = SIZE_MAX;
    Names async;
    std::set<string> driven;
    const Json *ranks = nullptr;
};

struct Topology {
    const Json &doc, &rows, &defs, &clocks;
    vector<Instance> nodes;
    vector<Definition> data;
    vector<size_t> sources;
    std::map<Endpoint,vector<Endpoint>> outgoing;
    std::set<Endpoint> scheduled;

    explicit Topology(const Json &root) : doc(root), rows(doc.at("instances")), defs(doc.at("definitions")),
        clocks(doc.at("clocks")), nodes(rows.size()), data(defs.size()), sources(clocks.size()) {}
    size_t definition(size_t i) const { return staticIndex<'D'>(rows.at(i).at("definition")); }
    const Definition &info(size_t i) const { return data.at(definition(i)); }
    size_t clock(size_t i) const { return staticIndex<'C'>(rows.at(i).at("clock")); }
    size_t child(size_t i, const Json &e, const string &path, bool self = false) const {
        size_t j = staticIndex<'I'>(e.at("instance"));
        if (!(self && j == i) && nodes.at(j).parent != i)
            reject(path + "/instance","Expected a direct child of " + iid(i));
        return j;
    }

    void ownership();
    void clockTable();
    void asynchronous(size_t i);
    void connections(size_t i);
    void execution();
    void checkRanks(size_t i, const Json &order, const string &path) const;
    void driver();
};

void Topology::ownership() {
    if (rows.empty() || doc.at("top") != "I0") reject("/top","Expected physical root I0",ErrorCode::IR_ENTRY);
    // Check preorder without following untrusted references recursively. Each
    // edge must own the next fresh node when it is popped from the DFS stack.
    vector<std::pair<size_t,string>> stack{{0,"/top"}};
    size_t next = 0, nextDef = 0;
    while (!stack.empty()) {
        auto [i,path] = std::move(stack.back());
        stack.pop_back();
        if (i != next++) reject(path,"Instances must form one tree in preorder",ErrorCode::IR_ID);
        const auto d = definition(i);
        const auto &def = defs.at(d);
        auto &local = data.at(d);
        const auto base = instancePath(i);
        if (d > nextDef) reject(base + "/definition","Definition out of first-use order",ErrorCode::IR_ID);
        if (d == nextDef) {
            ++nextDef;
            for (const auto &p : def.at("ports")) local.ports.emplace(str(p.at("name")),&p);
            const auto &impl = def.at("implementation");
            if (impl.contains("logic")) {
                local.logic = &impl.at("logic");
                for (const auto &tick : local.logic->at("ticks")) local.staged |= tick.contains("stage");
                for (const auto &s : local.logic->at("services")) local.services.emplace(str(s.at("port")),&s);
                for (const auto &o : local.logic->at("objects"))
                    if (o.at("kind") == "asyncQueue") local.queues.emplace(str(o.at("name")),&o);
            }
            for (const auto &[n,s] : def.at("childSlots").items()) {
                const auto p = "/definitions/" + to_string(d) + "/childSlots/" + n;
                const auto &name = str(s.at("name"));
                if (!local.logic || (!local.slots.empty() && name <= local.slots.rbegin()->first) ||
                    local.ports.contains(name)) reject(p + "/name","Invalid, duplicate or unsorted child slot");
                defs::count(s.at("dims"),p + "/dims");
                local.slots.emplace(name,&s);
            }
        }
        const auto &children = rows.at(i).at("children");
        std::map<string,size_t> used;
        for (size_t n = 0; n < children.size(); ++n) {
            const auto &c = children.at(n);
            const auto p = base + "/children/" + to_string(n);
            const auto &name = str(c.at("slot"));
            const auto &slot = lookup(local.slots,name,p + "/slot");
            const auto j = staticIndex<'I'>(c.at("instance"));
            auto &item = nodes.at(j);
            if (!j || item.parent != SIZE_MAX) reject(p + "/instance","Repeated or cyclic child");
            if (slot.at("module") != defs.at(definition(j)).at("module"))
                reject(p + "/instance","Child module differs from slot");
            if (coordinate(c,slot,p) != used[name]++) reject(p + "/coord","Expected row-major slot order");
            item.parent = i;
        }
        for (const auto &[name,slot] : local.slots)
            if (used[name] != defs::count(slot->at("dims"),base))
                reject(base + "/children","Incomplete child slot " + name);
        for (size_t n = children.size(); n-- > 0;)
            stack.emplace_back(staticIndex<'I'>(children[n].at("instance")),base + "/children/" + to_string(n) + "/instance");
    }
    if (next != rows.size()) reject(instancePath(next),"Unreachable instance",ErrorCode::IR_UNREACHABLE);
    if (nextDef != defs.size()) reject("/definitions/" + to_string(nextDef),"Unreachable definition",ErrorCode::IR_UNREACHABLE);

    // Identical local behavior can still belong to different compilation units.
    vector<vector<size_t>> units(defs.size());
    const auto &list = doc.at("inputs").at("units");
    for (size_t u = 0; u < list.size(); ++u)
        for (const auto &owner : list[u].at("owners")) units.at(staticIndex<'D'>(owner)).push_back(u);
    std::set<std::pair<vector<size_t>,string>> unique;
    for (size_t d = 0; d < defs.size(); ++d) {
        auto p = "/definitions/" + to_string(d);
        if (!unique.emplace(units[d],defs[d].dump()).second) reject(p,"Duplicate definition",ErrorCode::IR_ID);
        sortedBy(defs[d].at("ports"),p + "/ports","name");
        if (const auto *logic = data[d].logic) {
            sortedBy(logic->at("services"),p + "/implementation/logic/services","port");
            sortedBy(logic->at("queries"),p + "/implementation/logic/queries","port");
        }
        const auto &bindings = defs[d].at("bindings");
        auto key = [](const Json &b) { return std::tie(b.at("role"),b.at("name")); };
        for (size_t n = 1; n < bindings.size(); ++n)
            if (key(bindings[n-1]) >= key(bindings[n]))
                reject(p + "/bindings/" + to_string(n),"Bindings out of canonical order",ErrorCode::IR_ID);
    }
}

void Topology::clockTable() {
    std::map<string,size_t> independent;
    std::set<std::tuple<size_t,uint32_t,uint32_t>> divided;
    if (clocks.empty() || clocks[0].value("name","") != "root") reject("/clocks/0","Expected root source");
    for (size_t i = 0; i < clocks.size(); ++i) {
        const auto &c = clocks[i];
        const auto p = "/clocks/" + to_string(i);
        if (c.at("kind") == "source") {
            if (!independent.emplace(str(c.at("name")),i).second || independent.size() > 64)
                reject(p + "/name","Duplicate or excess clock source");
            sources[i] = i;
        } else {
            auto parent = staticIndex<'C'>(c.at("parent"));
            if (parent >= i) reject(p + "/parent","Clock parent must precede its divider");
            uint32_t divisor = c.at("divisor"), phase = c.at("phase");
            if (divisor <= 1 || phase >= divisor || !divided.emplace(parent,divisor,phase).second)
                reject(p,"Invalid or repeated divider");
            sources[i] = sources[parent];
        }
    }
    size_t bit = 1;
    for (const auto &[name,i] : independent)
        if (clocks[i].at("inputBit") != (i ? bit++ : 0))
            reject("/clocks/" + to_string(i) + "/inputBit","Incorrect clock mask position");
    std::set<size_t> used;
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto &row = rows[i];
        const auto p = instancePath(i);
        if (!i && boundary(row)) reject(p + "/clock","Top must inherit C0");
        size_t base = i ? clock(nodes[i].parent) : 0;
        if (row.contains("clockDomain")) {
            auto it = independent.find(str(row.at("clockDomain")));
            if (it == independent.end()) reject(p + "/clockDomain","Unknown independent clock");
            base = it->second;
        }
        const auto &c = clocks.at(clock(i));
        if (row.at("clockDiv") == 1) {
            if (clock(i) != base || row.at("clockPhase") != 0) reject(p + "/clock","Invalid inherited clock");
        } else if (!c.contains("parent") || staticIndex<'C'>(c.at("parent")) != base ||
                   c.at("divisor") != row.at("clockDiv") || c.at("phase") != row.at("clockPhase"))
            reject(p + "/clock","Divider disagrees with instance");
        used.insert(base);
        used.insert(clock(i));
        if (boundary(row))
            for (const auto &[name,port] : info(i).ports)
                if (port->contains("fields")) reject(p + "/clock","Transaction across clock boundary: " + name);
    }
    for (size_t i = 0; i < clocks.size(); ++i)
        if (!used.contains(i)) reject("/clocks/" + to_string(i),"Unused clock",ErrorCode::IR_UNREACHABLE);
}

// Validate frozen facts bottom-up. No clock or queue binding is installed by
// validation: the assembler uses the original table entries unchanged.
void Topology::asynchronous(size_t i) {
    const auto &row = rows[i];
    const auto &local = info(i);
    const auto base = instancePath(i);
    auto &ports = nodes[i].async;
    std::map<Slot,size_t> sides;
    std::set<std::pair<size_t,string>> attached;
    std::map<string,size_t> forwarded;
    auto bind = [&](const string &name, const Json &port, size_t caller, const string &path) {
        const auto &q = lookup(local.queues,name,path);
        bool enq = port.at("kind") == "enq";
        if (q.at("element") != port.at("element") || q.at(enq ? "enqWidth" : "deqWidth") != port.at("lanes"))
            reject(path,"Incompatible queue element type or lane count");
        if (!sides.emplace(Slot{name,enq},caller).second) reject(path,"Duplicate asynchronous queue binding");
    };
    for (const auto &[n,r] : row.at("asyncRoutes").items()) {
        const auto path = base + "/asyncRoutes/" + n;
        const auto &from = r.at("from"), &to = r.at("to");
        auto j = child(i,from,path + "/from");
        const auto &name = str(from.at("port"));
        const auto &port = lookup(info(j).ports,name,path + "/from/port");
        if (!port.contains("lanes") || port.contains("localQueue") || !from.at("coord").empty() ||
            !attached.emplace(j,name).second) reject(path + "/from","Invalid or repeated child asynchronous port");
        auto caller = staticIndex<'C'>(nodes[j].async.at(name)->at("callerClock"));
        if (to.at("kind") == "queue") {
            if (to.at("side") != port.at("kind")) reject(path + "/to/side","Wrong queue direction");
            bind(str(to.at("queue")),port,caller,path + "/to/queue");
        } else {
            const auto &target = str(to.at("port"));
            const auto &p = lookup(local.ports,target,path + "/to/port");
            if (p.at("kind") != port.at("kind") || p.contains("localQueue") || p.at("element") != port.at("element") ||
                p.at("lanes") != port.at("lanes") || !forwarded.emplace(target,caller).second)
                reject(path + "/to/port","Incompatible or repeated asynchronous forwarding");
        }
    }
    for (const auto &[n,r] : row.at("asyncPorts").items()) {
        auto p = base + "/asyncPorts/" + n;
        const auto &name = str(r.at("port"));
        const auto &port = lookup(local.ports,name,p + "/port");
        if (!port.contains("lanes") || !ports.emplace(name,&r).second)
            reject(p + "/port","Invalid or duplicate asynchronous port");
        auto it = forwarded.find(name);
        if (r.at("forwarded") != (it != forwarded.end())) reject(p + "/forwarded","Inconsistent forwarding");
        if (staticIndex<'C'>(r.at("callerClock")) != (it == forwarded.end() ? clock(i) : it->second))
            reject(p + "/callerClock","Inconsistent asynchronous caller clock");
        if (port.contains("localQueue")) bind(str(port.at("localQueue")),port,clock(i),p + "/port");
        else if (!i) reject(p + "/port","Unbound top asynchronous port");
    }
    for (const auto &[name,p] : local.ports)
        if (p->contains("lanes") && !ports.contains(name)) reject(base + "/asyncPorts","Missing port " + name);

    using Wire = std::pair<string,size_t>;
    std::set<Wire> wires;
    auto need = [&](size_t id) { if (id != clock(i)) wires.emplace("clock",id); };
    for (const auto &c : row.at("children")) {
        auto j = staticIndex<'I'>(c.at("instance"));
        for (const auto &[name,p] : info(j).ports)
            if (p->contains("lanes") && !p->contains("localQueue") && !attached.contains({j,name}))
                reject(base + "/asyncRoutes","Missing binding for " + iid(j) + "." + name);
        need(clock(j));
        for (const auto &w : rows[j].at("clockWires")) {
            auto id = staticIndex<'C'>(w.at("clock"));
            if (w.at("kind") == "clock") need(id);
            else wires.emplace("enable",id);
        }
    }
    std::set<string> queues;
    for (const auto &[n,q] : row.at("queueClocks").items()) {
        const auto path = base + "/queueClocks/" + n;
        const auto &name = str(q.at("queue"));
        if (!queues.insert(name).second || !sides.contains({name,true}) || !sides.contains({name,false}))
            reject(path + "/queue","Duplicate, unknown or unbound queue");
        auto writer = staticIndex<'C'>(q.at("writer")), reader = staticIndex<'C'>(q.at("reader"));
        if (writer != sides.at({name,true})) reject(path + "/writer","Writer clock mismatch");
        if (reader != sides.at({name,false})) reject(path + "/reader","Reader clock mismatch");
        bool cdc = sources[writer] != sources[reader];
        if (q.at("cdc") != cdc) reject(path + "/cdc","Incorrect clock domain crossing flag");
        if (cdc) {
            need(writer);
            need(reader);
        } else {
            need(sources[writer]);
            for (auto id : {writer,reader}) if (id != sources[id]) wires.emplace("enable",id);
        }
    }
    if (queues.size() != local.queues.size()) reject(base + "/queueClocks","Incomplete asynchronous queue clocks");
    for (const auto &[n,w] : row.at("clockWires").items())
        if (!wires.erase({str(w.at("kind")),staticIndex<'C'>(w.at("clock"))}))
            reject(base + "/clockWires/" + n,"Repeated or unnecessary clock wire");
    if (!wires.empty()) reject(base + "/clockWires","Missing clock wire");
}

void Topology::connections(size_t i) {
    const auto &row = rows[i];
    const auto &local = info(i);
    const auto base = instancePath(i);
    std::set<Endpoint> targets;
    std::map<std::pair<size_t,string>,size_t> coverage;
    for (const auto &[n,edge] : row.at("connections").items()) {
        const auto path = base + "/connections/" + n;
        const auto &a = edge.at("from"), &b = edge.at("to");
        auto j = child(i,a,path + "/from",true), k = child(i,b,path + "/to",true);
        const auto &an = str(a.at("port")), &bn = str(b.at("port"));
        const auto &from = lookup(info(j).ports,an,path + "/from/port");
        const auto &to = lookup(info(k).ports,bn,path + "/to/port");
        if (from.at("kind") != (j == i ? "service" : "request") || (j == i && k == i))
            reject(path + "/from","Expected local service or child request");
        if (to.at("kind") != "service" && !(k == i && to.at("kind") == "request"))
            reject(path + "/to","Expected service or local request");
        if (k != i && nodes[k].driven.contains(bn)) reject(path + "/to","Service already internally driven");
        if (!compatible(from,to)) reject(path,"Transaction signature mismatch");
        const Endpoint source{j,an,coordinate(a,from,path + "/from")};
        const Endpoint target{k,bn,coordinate(b,to,path + "/to")};
        if (!targets.insert(target).second) reject(path + "/to","Multiply driven transaction slot");
        auto &dest = outgoing[source];
        if (dest.empty()) ++coverage[{j,an}];
        else if (from.at("handshake") || std::any_of(from.at("fields").begin(),from.at("fields").end(),
                 [](const auto &f) { return f.at("role") == "resp"; }))
            reject(path + "/from","Cannot broadcast a transaction with ready or response");
        dest.push_back(target);
        if (k == i) nodes[i].driven.insert(bn);
    }
    auto check = [&](size_t j, const string &name, const Json &p, bool implemented) {
        size_t expected = implemented ? 0 : defs::count(p.at("dims"),base);
        if (coverage[{j,name}] != expected)
            reject(base + "/connections","Missing or conflicting coverage for " + iid(j) + "." + name);
    };
    for (const auto &[name,p] : local.ports)
        if (p->at("kind") == "service") check(i,name,*p,!local.logic || local.services.contains(name));
    for (const auto &child : row.at("children")) {
        auto j = staticIndex<'I'>(child.at("instance"));
        for (const auto &[name,p] : info(j).ports)
            if (p->at("kind") == "request") check(j,name,*p,false);
    }
    std::set<string> names;
    if (local.logic)
        for (const auto &o : local.logic->at("objects")) names.insert(str(o.at("name")));
    for (const auto &[n,a] : row.at("aliases").items()) {
        const auto path = base + "/aliases/" + n;
        const auto &name = str(a.at("name"));
        if (local.ports.contains(name) || local.slots.contains(name) || !names.insert(name).second)
            reject(path + "/name","Conflicting alias " + name);
        if (a.at("targets").size() != defs::count(a.at("dims"),path + "/dims"))
            reject(path + "/targets","Alias shape mismatch");
        const Json *first = nullptr;
        for (const auto &[t,e] : a.at("targets").items()) {
            const auto where = path + "/targets/" + t;
            auto j = child(i,e,where);
            const auto &port = str(e.at("port"));
            const auto &p = lookup(info(j).ports,port,where + "/port");
            if (p.at("kind") != a.at("kind") || (first && !compatible(*first,p)))
                reject(where,"Alias target signature mismatch");
            auto slot = coordinate(e,p,where);
            if (a.at("kind") == "service") {
                if (first && p.at("dims") != first->at("dims")) reject(where,"Alias port shape mismatch");
                if (nodes[j].driven.contains(port) || !targets.emplace(j,port,slot).second)
                    reject(where,"Alias targets an already driven service");
            }
            first = &p;
        }
    }
}

[[noreturn]] void scheduleError(const string &path, const string &message) {
    reject(path,message,ErrorCode::IR_STAGE);
}

void Topology::checkRanks(size_t i, const Json &order, const string &path) const {
    const auto &local = info(i);
    if (!local.logic || order.empty()) scheduleError(path,"Unexpected logic rank table");
    const auto &ticks = local.logic->at("ticks");
    size_t expected = ticks.size();
    for (const auto &[name,_] : local.services) expected += defs::count(local.ports.at(name)->at("dims"),path);
    std::set<Slot> seen;
    std::map<string,size_t> previous;
    int64_t priority = INT64_MAX;
    for (const auto &[n,item] : order.items()) {
        string p = path + "/" + n;
        int64_t value = 0;
        if (item.at("kind") == "tick") {
            uint32_t t = item.at("index");
            if (t >= ticks.size() || !seen.emplace("",t).second) scheduleError(p,"Invalid or repeated tick rank");
            if (ticks[t].contains("stage")) {
                const auto &stage = ticks[t].at("stage");
                auto &next = previous[str(stage.at("pipeline"))];
                if (next > t) scheduleError(p,"Reversed stage ranks");
                next = size_t(t)+1;
                if (stage.at("name") == "__vul_sp_input") value = INT64_MIN;
            }
        } else {
            const auto &name = str(item.at("port"));
            uint32_t slot = item.at("slot");
            if (!local.services.contains(name) || slot >= defs::count(local.ports.at(name)->at("dims"),p) ||
                !seen.emplace(name,slot).second) scheduleError(p,"Invalid or repeated local service rank");
            value = local.services.at(name)->value("priority",0);
        }
        if (value > priority) scheduleError(p,"Logic rank contradicts priority");
        priority = value;
    }
    if (seen.size() != expected) scheduleError(path,"Incomplete local logic ranks");
}

void Topology::execution() {
    const auto &plan = doc.at("execution");
    for (const auto &[n,r] : plan.at("logicOrder").items()) {
        auto i = staticIndex<'I'>(r.at("instance"));
        const auto p = "/execution/logicOrder/" + n;
        if (nodes[i].ranks) scheduleError(p + "/instance","Duplicate logic rank table");
        nodes[i].ranks = &r.at("order");
        checkRanks(i,*nodes[i].ranks,p + "/order");
    }
    const auto &list = plan.at("domains");
    const auto expected = domains(rows);
    if (list.size() != expected.size()) scheduleError("/execution/domains","Incomplete clock domain coverage");
    for (size_t n = 0; n < list.size(); ++n) {
        const auto &d = list[n];
        const auto &[root,members] = expected[n];
        const auto path = "/execution/domains/" + to_string(n);
        if (staticIndex<'I'>(d.at("root")) != root || staticIndex<'C'>(d.at("clock")) != clock(root))
            scheduleError(path,"Wrong domain root, clock or traversal order");
        bool staged = false;
        size_t actions = 0;
        std::set<size_t> owners;
        for (auto i : members) {
            staged |= info(i).staged;
            owners.insert(i);
            if (const auto *logic = info(i).logic)
                actions += logic->at("ticks").size() + logic->at("pipelines").size();
        }
        for (auto i : members) {
            const auto &local = info(i);
            bool ranks = staged && local.logic && (!local.services.empty() || !local.logic->at("ticks").empty());
            if (ranks != bool(nodes[i].ranks))
                scheduleError("/execution/logicOrder","Incorrect rank coverage for " + iid(i));
        }
        const bool sim = doc.at("target").at("route") == "sim";
        if (d.at("mode") != (!sim ? "hardware" : staged ? "flat" : "hierarchical"))
            scheduleError(path + "/mode","Execution mode incompatible with route or lowered stages");
        if (!sim) continue;
        if (!staged) {
            for (const auto &[u,update] : d.at("updates").items()) {
                const auto p = path + "/updates/" + u;
                auto i = staticIndex<'I'>(update.at("owner"));
                if (!owners.erase(i)) scheduleError(p + "/owner","Repeated or nonmember update");
                std::set<size_t> order{i};
                for (const auto &c : rows[i].at("children")) {
                    auto j = staticIndex<'I'>(c.at("instance"));
                    if (!boundary(rows[j])) order.insert(j);
                }
                for (const auto &[k,ref] : update.at("order").items())
                    if (!order.erase(staticIndex<'I'>(ref))) scheduleError(p + "/order/" + k,"Invalid or repeated update");
                if (!order.empty()) scheduleError(p + "/order","Missing local update");
            }
            if (!owners.empty()) scheduleError(path + "/updates","Missing domain member");
            continue;
        }
        std::set<std::tuple<size_t,bool,size_t>> seen;
        std::map<std::pair<size_t,string>,size_t> stages;
        for (const auto &[k,action] : d.at("actions").items()) {
            auto i = staticIndex<'I'>(action.at("instance"));
            const auto pos = action.at("index").get<size_t>();
            const auto pathHere = path + "/actions/" + k;
            const bool tick = action.at("kind") == "tick";
            const auto *logic = info(i).logic;
            if (!owners.contains(i) || !logic || !seen.emplace(i,tick,pos).second)
                scheduleError(pathHere,"Duplicate or nonmember action");
            const auto &bodies = logic->at(tick ? "ticks" : "pipelines");
            if (pos >= bodies.size()) scheduleError(pathHere + "/index","Action index out of range");
            if (tick && bodies[pos].contains("stage")) {
                auto &next = stages[{i,str(bodies[pos].at("stage").at("pipeline"))}];
                if (next > pos) scheduleError(pathHere,"Reversed stage actions");
                next = pos+1;
            }
        }
        if (seen.size() != actions) scheduleError(path + "/actions","Incomplete action coverage");
    }
}

void Topology::driver() {
    const auto &driver = doc.at("driver");
    Names ports;
    sortedBy(driver.at("ports"),"/driver/ports","name");
    std::set<string> services;
    size_t bindings = 0, callbacks = 0;
    for (const auto &[n,p] : driver.at("ports").items()) {
        const auto &name = str(p.at("name"));
        const auto where = "/driver/ports/" + n;
        const auto &dut = lookup(info(0).ports,name,where + "/name");
        const auto &kind = p.at("kind");
        if (!ports.emplace(name,&p).second || (nodes[0].driven.contains(name) && kind == "request") ||
            dut.at("kind") != (kind == "request" ? "service" : kind == "service" ? "request" : "query") ||
            !compatible(p,dut) || (p.contains("dims") && p.at("dims") != dut.at("dims")))
            reject(where,"Driver port conflicts with top interface");
        if (kind == "query" && dut.at("debug") && doc.at("target").at("release") &&
            doc.at("target").at("route") != "sim")
            reject(where,"Release driver references debug query");
        size_t count = kind == "query" ? 1 : defs::count(p.at("dims"),where);
        bindings += count;
        if (kind == "service") {
            services.insert(name);
            callbacks += count;
        }
    }
    std::set<Slot> bound;
    for (const auto &[n,b] : driver.at("bindings").items()) {
        const auto where = "/driver/bindings/" + n;
        const auto &name = str(b.at("port"));
        const auto &port = lookup(ports,name,where + "/port");
        const auto &dut = b.at("dut");
        if (!bound.emplace(name,coordinate(b,port,where)).second) reject(where,"Repeated driver binding");
        // Both backend wrapper ABIs bind by name and row-major slot.
        if (dut.at("instance") != "I0" || dut.at("port") != name || dut.at("coord") != b.at("coord"))
            reject(where + "/dut","Driver binding differs from top interface slot");
    }
    if (bindings != bound.size()) reject("/driver/bindings","Missing driver bindings");
    for (const auto &[n,s] : driver.at("services").items()) {
        const auto where = "/driver/services/" + n;
        const auto &name = str(s.at("port"));
        if (!services.erase(name)) reject(where + "/port","Invalid or repeated driver service");
        if (s.contains("ready") != ports.at(name)->at("handshake"))
            reject(where + "/ready","Driver readiness disagrees with handshake",ErrorCode::IR_HANDSHAKE);
    }
    if (!services.empty()) reject("/driver/services","Missing driver service");

    // Fixed calls carry explicit slot IDs. Propagate their phase through
    // concrete forwarding edges without inspecting or scheduling user code.
    vector<Endpoint> pending;
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (auto *logic = info(i).logic)
            for (const auto &pipe : logic->at("pipelines"))
                for (const auto &call : pipe.at("calls"))
                    for (const auto &slot : call.at("slots"))
                        pending.emplace_back(i,str(call.at("port")),slot.get<uint32_t>());
        const auto &impl = defs.at(definition(i)).at("implementation");
        if (impl.contains("dependencies") && impl.at("dependencies").at("calls").contains("tick"))
            for (const auto &name : impl.at("dependencies").at("calls").at("tick"))
                pending.emplace_back(i,str(name),0);
    }
    while (!pending.empty()) {
        auto e = std::move(pending.back());
        pending.pop_back();
        if (!scheduled.insert(e).second) continue;
        if (auto it = outgoing.find(e); it != outgoing.end())
            pending.insert(pending.end(),it->second.begin(),it->second.end());
    }
    std::set<Slot> seen;
    for (const auto &[n,c] : driver.at("callbacks").items()) {
        const auto where = "/driver/callbacks/" + n;
        const auto &name = str(c.at("port"));
        const auto &port = lookup(ports,name,where + "/port");
        auto slot = coordinate(c,port,where);
        if (port.at("kind") != "service" || !seen.emplace(name,slot).second)
            reject(where,"Invalid or repeated driver callback");
        if (scheduled.contains({0,name,slot}) && c.at("phase") != "execute")
            scheduleError(where + "/phase","Synchronous callback must run during sim_execute");
    }
    if (seen.size() != callbacks) reject("/driver/callbacks","Missing driver callbacks");
}
} // namespace

// Group a preorder tree by paths without coordinates. A child path is always
// first encountered after its parent path. Walk paths in reverse order so
// that every signature uses the computed child variants, never the variant
// numbers claimed by the package. Within each path retain first-use order.
vector<uint32_t> planVariants(const Json &root) {
    const auto &rows = root.at("instances");
    struct Node {
        size_t parent = SIZE_MAX, path = 0, ordinal = 0;
        string slot;
        const Json *ranks = nullptr;
    };
    vector<Node> nodes(rows.size());
    for (const auto &r : root.at("execution").at("logicOrder"))
        nodes.at(staticIndex<'I'>(r.at("instance"))).ranks = &r.at("order");

    vector<vector<size_t>> members(1);
    std::map<std::pair<size_t,string>,size_t> paths;
    for (size_t i = 0; i < rows.size(); ++i) {
        members[nodes[i].path].push_back(i);
        const auto &children = rows[i].at("children");
        for (size_t n = 0; n < children.size(); ++n) {
            const auto &child = children[n];
            auto &node = nodes.at(staticIndex<'I'>(child.at("instance")));
            node.parent = i;
            node.ordinal = n;
            node.slot = child.at("slot");
            auto [path,first] = paths.emplace(std::make_pair(nodes[i].path,node.slot),members.size());
            if (first) members.emplace_back();
            node.path = path->second;
        }
    }
    vector<uint32_t> variants(rows.size());
    for (auto group = members.rbegin(); group != members.rend(); ++group) {
        std::map<Json,uint32_t> signatures;
        uint32_t next = 0;
        for (auto i : *group) {
            const auto &node = nodes[i];
            Json key = rows[i];
            key.erase("variant");
            if (node.ranks) key["logicOrder"] = *node.ranks;
            auto relative = [&](Json &e) {
                auto j = staticIndex<'I'>(e.at("instance"));
                e.at("instance") = i == j ? 0 : nodes[j].ordinal+1;
            };
            for (auto &c : key.at("children"))
                c.at("instance") = variants.at(staticIndex<'I'>(c.at("instance")));
            for (auto &c : key.at("connections")) {
                relative(c.at("from"));
                relative(c.at("to"));
            }
            for (auto &alias : key.at("aliases"))
                for (auto &t : alias.at("targets")) relative(t);
            for (auto &r : key.at("asyncRoutes")) relative(r.at("from"));
            auto [entry,first] = signatures.try_emplace(std::move(key),next);
            if (first) {
                if (next && node.parent != SIZE_MAX) {
                    auto d = staticIndex<'D'>(rows.at(node.parent).at("definition"));
                    const auto &slots = root.at("definitions").at(d).at("childSlots");
                    auto reserved = [&] {
                        auto name = variantName(node.slot, next);
                        return std::any_of(slots.begin(),slots.end(),[&](const Json &s) { return s.at("name") == name; });
                    };
                    while (reserved()) ++next;
                }
                entry->second = next++;
            }
            variants[i] = entry->second;
        }
    }
    return variants;
}

void validateTree(const Json &normalized) {
    Topology t(normalized);
    t.ownership();
    t.clockTable();
    for (size_t i = t.nodes.size(); i-- > 0;) {
        t.asynchronous(i);
        t.connections(i);
    }
    t.execution();
    auto variants = planVariants(normalized);
    for (size_t i = 0; i < variants.size(); ++i)
        if (variants[i] != t.rows[i].at("variant"))
            tree::reject(tree::instancePath(i) + "/variant","Variant disagrees with its generation group");
    if (normalized.contains("driver")) t.driver();
}
} // namespace vulir::statics
