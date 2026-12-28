#include "validation.hpp"
#include <charconv>

namespace vulir::statics {
namespace {
const auto &str(const Json &j) { return j.get_ref<const string &>(); }
void check(bool ok, const string &path) {
    if (!ok) raiseDiagnostic(failure(ErrorCode::IR_BIND, "Invalid trace or breakpoint binding", path));
}

// Resolve a single recorded leaf without expanding the Cartesian product or
// running the matcher again. The flattened index also identifies a port slot.
bool coordinates(std::string_view &path, const Json &dims, uint32_t *slot = nullptr) {
    uint32_t flat = 0;
    for (const auto &dim : dims) {
        if (!path.starts_with('[')) return false;
        path.remove_prefix(1);
        uint32_t n;
        const auto *end = path.data() + path.size();
        auto [next,err] = std::from_chars(path.data(),end,n);
        if (err != std::errc() || next == end || *next != ']' || n >= dim.get<uint32_t>() ||
            (path.front() == '0' && next != path.data()+1)) return false;
        flat = flat * dim.get<uint32_t>() + n;
        path.remove_prefix(next + 1 - path.data());
    }
    if (slot) *slot = flat;
    return true;
}

const Json *named(const Json &list, std::string_view name) {
    for (const auto &record : list) if (str(record.at("name")) == name) return &record;
    return nullptr;
}

bool shape(const Json &sig, uint32_t bits, bool fixed = false, bool sign = false) {
    return sig.at("bits") == bits && sig.at("fixint") == fixed && sig.at("signed") == sign;
}

bool leaf(const Json &root, const Json &sig, const Json &ref, std::string_view suffix) {
    const auto &types = root.at("types");
    auto i = staticIndex<'T'>(ref);
    for (size_t depth = 0; depth < types.size(); ++depth) {
        const auto &type = types.at(i);
        if (type.at("kind") == "struct") {
            if (!suffix.starts_with('.')) return false;
            suffix.remove_prefix(1);
            auto name = suffix.substr(0,suffix.find_first_of(".["));
            auto member = named(type.at("members"),name);
            suffix.remove_prefix(name.size());
            if (!member || !coordinates(suffix,member->at("dims"))) return false;
            i = staticIndex<'T'>(member->at("type"));
        } else if (type.at("kind") == "alias") {
            if (!coordinates(suffix,type.at("dims"))) return false;
            i = staticIndex<'T'>(type.at("base"));
        } else return suffix.empty() && shape(sig,type.at("bits"),type.at("kind") == "int",type.at("signed"));
    }
    return false;
}

bool validSignal(const Json &root, const Json &sig, size_t instance) {
    auto definition = [&](const Json &inst) -> const Json & {
        return root.at("definitions").at(staticIndex<'D'>(inst.at("definition")));
    };
    const auto &inst = root.at("instances").at(instance);
    const auto &def = definition(inst);
    const auto &logic = def.at("implementation").at("logic");
    const auto &k = str(sig.at("kind"));
    uint32_t slot = sig.at("slot");
    std::string_view path = str(sig.at("path"));
    if (k == "register") {
        if (slot) return false;
        for (const auto &obj : logic.at("objects")) {
            if (obj.at("kind") != "register") continue;
            const auto &prefix = str(obj.at(obj.contains("tracePath") ? "tracePath" : "name"));
            if (!path.starts_with(prefix)) continue;
            auto suffix = path.substr(prefix.size());
            if (coordinates(suffix,obj.at("dims")) && leaf(root,sig,obj.at("type"),suffix)) return true;
        }
        return false;
    }
    if (k == "stage") {
        const auto &ticks = logic.at("ticks");
        if (slot >= ticks.size() || !ticks.at(slot).contains("stage")) return false;
        const auto &stage = ticks.at(slot).at("stage");
        auto prefix = str(stage.at("pipeline")) + "." + str(stage.at("name")) + ".";
        if (stage.at("name") == "__vul_sp_input" || !path.starts_with(prefix)) return false;
        path.remove_prefix(prefix.size());
        if (path == "stall_site") return shape(sig,32);
        for (auto name : {"present","kill","eval","blocked","stop","flush","fire"})
            if (path == name) return shape(sig,1);
        return false;
    }
    auto name = path.substr(0,path.find_first_of(".["));
    path.remove_prefix(name.size());
    const auto *alias = named(inst.at("aliases"),name);
    const auto *port = named(def.at("ports"),name);
    uint32_t flat;
    if (alias && alias->at("kind") == "service") {
        if (slot >= alias->at("targets").size()) return false;
        const auto &target = alias->at("targets").at(slot);
        const auto &child = root.at("instances").at(staticIndex<'I'>(target.at("instance")));
        port = named(definition(child).at("ports"),str(target.at("port")));
    }
    if (!port || !port->contains("fields") || !coordinates(path,(alias ? alias : port)->at("dims"),&flat)
        || slot != flat || !path.starts_with('.')) return false;
    path.remove_prefix(1);
    if (k == "call") return path == "__call__" && shape(sig,1);
    if (k == "return") return port->at("handshake") && path == "__return__" && shape(sig,1);
    auto fieldName = path.substr(0,path.find_first_of(".["));
    const auto *field = named(port->at("fields"),fieldName);
    return field && field->at("role") == (k == "argument" ? "arg" : "resp") &&
        leaf(root,sig,field->at("type"),path.substr(fieldName.size()));
}
} // namespace

void validateTrace(const Json &root) {
    const auto &trace = root.at("inputs").at("trace");
    const auto &signals = trace.at("signals");
    const auto &instances = root.at("instances");
    vector<string> prefixes(instances.size());
    prefixes.at(0) = "top";
    for (size_t i = 0; i < instances.size(); ++i)
        for (const auto &child : instances.at(i).at("children")) {
            auto &prefix = prefixes.at(staticIndex<'I'>(child.at("instance")));
            prefix = prefixes[i] + "::" + str(child.at("slot"));
            for (const auto &coord : child.at("coord")) prefix += "[" + coord.dump() + "]";
        }
    std::set<std::pair<size_t,string>> seen;
    size_t previous = 0;
    for (size_t i = 0; i < signals.size(); ++i) {
        const auto &sig = signals.at(i);
        auto path = "/inputs/trace/signals/" + std::to_string(i);
        auto inst = staticIndex<'I'>(sig.at("instance"));
        check(inst < instances.size() && inst >= previous,path + "/instance");
        previous = inst;
        check(seen.emplace(inst,str(sig.at("path"))).second,path + "/path");
        check(validSignal(root,sig,inst),path);
    }
    if (!trace.at("breaks").empty())
        check(trace.contains("history") && trace.at("history") != "0","/inputs/trace/history");
    const std::set<string> operators{"==","!=","<",">","<=",">="};
    size_t i = 0;
    for (const auto &bp : trace.at("breaks")) {
        auto base = "/inputs/trace/breaks/" + std::to_string(i++) + "/conditions";
        check(!bp.at("conditions").empty(),base);
        size_t j = 0;
        for (const auto &c : bp.at("conditions")) {
            auto path = base + "/" + std::to_string(j++);
            size_t pos = c.at("signal");
            check(pos < signals.size(),path + "/signal");
            const auto &sig = signals.at(pos);
            auto user = prefixes.at(staticIndex<'I'>(sig.at("instance")));
            string runtime = user;
            for (size_t p = 0; (p = runtime.find("::",p)) != string::npos; ++p) runtime.replace(p,2,".");
            check(c.at("runtimeName") == runtime + "." + str(sig.at("path")),path + "/runtimeName");
            check(c.at("userRef") == user + "." + str(sig.at("path")),path + "/userRef");
            check(c.at("signed") == sig.at("signed"),path + "/signed");
            check(c.at("requireSample") == (sig.at("kind") != "register" && sig.at("kind") != "call"),
                  path + "/requireSample");
            check(operators.contains(str(c.at("comparison"))),path + "/comparison");
            const auto &bits = str(c.at("expectedBits"));
            check(bits.size() == sig.at("bits") && bits.find_first_not_of("01") == string::npos,
                  path + "/expectedBits");
        }
    }
}
} // namespace vulir::statics
