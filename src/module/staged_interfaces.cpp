// Bind controls issued by ordinary module actions to the same wires as the
// staged ticks. A service executes synchronously in the action of its caller.
#include "instance.hpp"
#include "apiinline/utils.hpp"
#include "call_analysis.hpp"
#include "staged_entry.hpp"
#include <algorithm>
#include <set>

namespace vulmodule::detail {
namespace {
using namespace apiinline;
using Pipe = VulStagedPipeline;

string location(const VulDebugLoc &loc) {
    return loc.file + ":" + std::to_string(loc.line) + ":" + std::to_string(loc.column);
}

// With no stop or cancellation source every slot can always advance.
// TestMain can then observe readiness before sim_execute, even with a full S1.
bool alwaysReady(const VulStaticModuleInstance &mod, const Pipe &pipe) {
    auto control = [](const vector<string> &lines, const string &name) {
        auto tokens = tokenizeWithLibclang(joinCode(lines));
        for (size_t i = 0; i + 2 < tokens.size(); ++i)
            if (tokens[i].spelling == name && tokens[i+1].spelling == "." &&
                (tokens[i+2].spelling == "stall" || tokens[i+2].spelling == "flush")) return true;
        return false;
    };
    for (const auto &stage : pipe.stages)
        if (control(stage.codelines, stage.name)) return false;
    for (const auto &[name, service] : mod.serv_logic_blocks)
        if (control(service.codelines, pipe.name)) return false;
    for (const auto &tick : mod.tick_blocks)
        if (control(tick.codelines, pipe.name)) return false;
    return true;
}

enum class Body { Tick, Service, Ready, Query };
struct Interface {
    StagedContext &ctx;
    const Pipe &pipe;
    string base = stagedPrefix(pipe);
    bool writer = false;
    bool constantReady = !pipe.iregs.empty() && alwaysReady(ctx.instance, pipe);
    std::set<string> parameters;
    std::set<string> inputs, outputs, stages;

    Interface(StagedContext &ctx, const Pipe &pipe) : ctx(ctx), pipe(pipe) {
        for (const auto &f : pipe.iregs) inputs.insert(f.name);
        for (const auto &f : pipe.oregs) outputs.insert(f.name);
        for (const auto &s : pipe.stages) stages.insert(s.name);
        if (!pipe.ovalid.empty()) outputs.insert(pipe.ovalid);
    }

    bool rewrite(vector<string> &lines, VulDebugLocs &debug, Body body, bool ready = false, bool arrayed = false) {
        if (lines.empty()) return false;
        for (auto &line : lines) if (!line.ends_with('\n')) line += '\n';
        const auto code = joinLines(lines);
        auto tokens = tokenizeWithLibclang(code);
        std::erase_if(tokens, [](const auto &token) { return token.kind == CXToken_Comment; });
        vector<Replacement> edits;
        auto at = [&](size_t i) -> string { return i < tokens.size() ? tokens[i].spelling : ""; };
        auto fail = [&](size_t i, string reason) {
            const auto offset = tokens[i].start;
            size_t line = std::count(code.begin(), code.begin() + offset, '\n');
            auto loc = line < debug.size() ? debug[line] : pipe.declaration_loc;
            loc.column += offset - (code.rfind('\n', offset) + 1);
            throw VulException(reason + " in " + pipe.name + " at " + location(loc));
        };
        std::set<size_t> pushes;
        for (size_t i = 0; i < tokens.size(); ++i) {
            const auto &id = tokens[i].spelling;
            if (i && (at(i-1) == "." || at(i-1) == "->" || at(i-1) == "::")) continue;
            if (parameters.contains(id)) continue;
            if (stages.contains(id) && at(i+1) == "." &&
                (at(i+2) == "stall" || at(i+2) == "flush" || at(i+2) == "isstalled"))
                fail(i, "E_SP_CONTROL: stage control is private to " + id);
            if (inputs.contains(id)) fail(i, "E_SP_ENTRY: use pushnext to load IREG " + id);
            if (auto port = ctx.ports.find(id); port != ctx.ports.end() && !port->second.rets.empty()) {
                string index;
                int open, close;
                if (parseRequestCall(code, tokens, i, index, open, close)) {
                    const auto args = splitTopLevelArgRanges(tokens, open + 1, close - 1);
                    const auto &order = port->second.param_order;
                    for (size_t j = 0; j < std::min(args.size(), order.size()); ++j) {
                        if (order[j].kind != VulReqServParamKind::Resp) continue;
                        auto dst = args[j];
                        while (!dst.empty() && dst.front().spelling == "(") dst = dst.subspan(1);
                        if (dst.empty()) continue;
                        const auto &name = dst.front().spelling;
                        if (outputs.contains(name) && !parameters.contains(name))
                            fail(dst.data() - tokens.data(), "E_SP_OUT: cannot use " + name + " as RESP of " + id);
                    }
                }
            }
            if (outputs.contains(id)) {
                size_t end = i+1;
                const bool explicitGet = at(end) == "." && at(end+1) == "get" && at(end+2) == "(" && at(end+3) == ")";
                if (explicitGet) end += 4;
                while (at(end) == "." && at(end+2) != "(") end += 2;
                static const std::set<string> writes{"=", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<=", ">>=", "++", "--"};
                if (writes.contains(at(end)) || (i && (at(i-1) == "++" || at(i-1) == "--")) ||
                    (at(end) == "." && (at(end+1) == "setnext" || at(end+1) == "holdnext" || at(end+1) == "resetnext")))
                    fail(i, "E_SP_OUT: read-only output " + id);
                edits.push_back({tokens[i].start, tokens[i].end,
                                 base + "result_" + id + (explicitGet ? "" : ".get()")});
            }
            if (id != pipe.name) continue;
            if (at(i+1) != "." || at(i+3) != "(" || body == Body::Query)
                fail(i, "E_SP_CONTROL: invalid pipeline access " + id);
            const auto method = at(i+2);
            int end = findMatching(tokens, i+3, "(", ")");
            if (end < 0) fail(i, "E_SP_CONTROL: missing ')' for " + method);
            if (method != "pushnext" && size_t(end) != i+4)
                fail(i, "E_SP_CONTROL: unexpected arguments to " + method);
            if (method == "can_push") {
                if (inputs.empty()) fail(i, "E_SP_ENTRY: can_push requires IREG");
                edits.push_back({tokens[i].start, tokens[end].end, constantReady ? "__vul_sp_rstn" : base + "can_push"});
                continue;
            }
            if (at(end+1) != ";" || body == Body::Ready ||
                (i && at(i-1) != ";" && at(i-1) != "{" && at(i-1) != "}" &&
                 at(i-1) != ")" && at(i-1) != "else" && at(i-1) != "do" && at(i-1) != ":"))
                fail(i, "E_SP_CONTROL: expected a standalone " + method + " statement");
            if (method == "stall" || method == "flush") {
                edits.push_back({tokens[i].start, tokens[end].end, base + (method == "stall" ? "hold" : "clear") + " = true"});
                continue;
            }
            if (method != "pushnext") fail(i, "E_SP_CONTROL: unknown control " + method);
            if (inputs.empty()) fail(i, "E_SP_ENTRY: pushnext requires IREG");
            if (arrayed || writer) fail(i, "E_SP_ENTRY: multiple writers of pushnext");
            pushes.insert(i);
            const auto args = splitTopLevelArgRanges(tokens, i+4, end-1);
            if (args.size() != pipe.iregs.size()) fail(i, "E_SP_ENTRY: pushnext must supply all IREGs in order");
            // Preserve the argument tokens and their source positions. Each
            // expression is evaluated exactly once, before any data is committed.
            uint32_t begin = tokens[i].start;
            for (size_t j = 0; j < args.size(); ++j) {
                if (args[j].empty()) fail(i, "E_SP_ENTRY: empty pushnext argument");
                const auto &input = pipe.iregs[j];
                string prefix = j ? "); " : "{ ";
                edits.push_back({begin, args[j].front().start, prefix + base + "in_" + input.name + ".setnext("});
                begin = args[j].back().end;
            }
            edits.push_back({begin, tokens[end+1].end, "); " + base + "push = true; }"});
        }
        EntryFlow flow(tokens, pipe.name, pushes, fail);
        bool authorized = body == Body::Ready && flow.authorizes();
        if (!pushes.empty()) {
            flow.check(ready);
            writer = true;
        }
        if (!edits.empty()) {
            auto result = applyReplacementsWithDebug(lines, debug, std::move(edits));
            lines = std::move(result.lines);
            debug = std::move(result.debug);
        }
        return authorized;
    }

    void run() {
        auto &mod = ctx.instance;
        for (auto &tick : mod.tick_blocks) rewrite(tick.codelines, tick.codelines_debug, Body::Tick);
        for (auto &[name, service] : mod.serv_logic_blocks) {
            const auto &port = mod.services.at(name);
            for (const auto &arg : port.args) parameters.insert(arg.name);
            for (const auto &ret : port.rets) parameters.insert(ret.name);
            bool ready = rewrite(service.cond_codelines, service.cond_codelines_debug, Body::Ready);
            rewrite(service.codelines, service.codelines_debug, Body::Service, ready, port.is_arrayed);
            parameters.clear();
        }
        for (auto &[name, query] : mod.query_logic_blocks)
            rewrite(query.codelines, query.codelines_debug, Body::Query);
    }
};
} // namespace

void lowerStagedInterfaces(StagedContext &ctx) {
    auto &mod = ctx.instance;
    // Both readiness and ownership must use the same active branches as
    // scheduling. Keep statement boundaries, scopes, and debug offsets for
    // all subsequent lowering passes.
    auto select = [&](vector<string> &lines, const string &action, const VulDebugLoc &loc, bool arrayed = false) {
        if (std::none_of(lines.begin(), lines.end(), [](const auto &s) { return s.find("constexpr") != string::npos; })) return;
        for (auto &line : lines) if (!line.ends_with('\n')) line += '\n';
        string code = joinLines(lines);
        for (const auto &t : tokenizeWithLibclang(code)) {
            if (arrayed && (t.spelling == "IDX" || t.spelling == "IDX_DIM")) return;
            if (t.kind == CXToken_Comment)
                for (size_t i = t.start; i < t.end; ++i) if (code[i] != '\n') code[i] = ' ';
        }
        try {
            lines = splitLinesKeepEnds(activeConstexprCode(std::move(code), mod.connection_config, true));
        } catch (const VulException &e) {
            throw VulException("E_SP_CONTROL: " + location(loc) + " " + action + ": " + e.getError().msg);
        }
    };
    for (auto &tick : mod.tick_blocks) select(tick.codelines, "TICK_IMPL", tick.declaration_loc);
    for (auto &[name, service] : mod.serv_logic_blocks)
        select(service.codelines, "SERVICE " + name, mod.declaration(name), mod.services.at(name).is_arrayed);
    for (const auto &pipe : mod.staged_pipelines) Interface(ctx, pipe).run();
}
} // namespace vulmodule::detail
