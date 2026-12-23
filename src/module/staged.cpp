// Shared lowering for explicit pipelines. The two emitters already implement
// synchronous registers, combinational wires, transaction calls and tick bodies.
// Keep all decisions about slot lifetime in one place, before domain scheduling.
#include "detail.hpp"
#include "stage_sites.hpp"
#include "apiinline/utils.hpp"
#include "debugmap.hpp"
#include "instance_graph.h"
#include "types/layout.hpp"
#include <algorithm>
#include <set>

namespace vulmodule::detail {
namespace {
using namespace apiinline;

string location(const VulDebugLoc &loc) {
    return loc.file + ":" + std::to_string(loc.line) + ":" + std::to_string(loc.column);
}

void bindFields(const StagedContext &ctx, VulStagedPipeline &pipe) {
    vulgeneric::PackedLayout layout(ctx.local_config_library);
    auto bind = [&](VulStageField &field) {
        VulErrorContextGuard guard(field.name + " at " + location(field.declaration_loc));
        field.signature = parseTypeSignature(field.type, ctx.local_config_lib);
        auto base = vulgeneric::canonicalType(field.signature, ctx.local_config_library);
        if (layout.type(base).kind == "alias")
            throw VulException("E_SP_TYPE: array aliases are not pipeline fields");
    };
    for (auto &input : pipe.iregs) bind(input);
    for (auto &output : pipe.oregs) bind(output);
    std::set<string> common;
    auto declare = [&](auto &visible, const auto &item) {
        const string &id = item.name;
        if (ctx.instance.declaration_locs.contains(id) || ctx.ports.contains(id) ||
            ctx.local_config_lib.contains(id) || !visible.insert(id).second)
            throw VulException("E_SP_NAME: conflicting name " + id + " at " + location(item.declaration_loc));
    };
    for (const auto &stage : pipe.stages) declare(common, stage);
    for (size_t i = 0; i < pipe.stages.size(); ++i) {
        auto &stage = pipe.stages[i];
        VulErrorContextGuard guard("STAGE " + stage.name + " at " + location(stage.declaration_loc));
        auto visible = common;
        if (i) for (const auto &input : pipe.stages[i-1].outputs) declare(visible, input);
        for (auto &field : stage.outputs) {
            VulErrorContextGuard edge(stage.name + " -> " + pipe.stages[i+1].name);
            declare(visible, field);
            bind(field);
        }
        for (auto &state : stage.states) {
            declare(visible, state);
            bind(state);
        }
    }
}

bool member(TokenRange tokens, size_t i) {
    return i && (tokens[i-1].spelling == "." || tokens[i-1].spelling == "->" || tokens[i-1].spelling == "::");
}

struct Lowering {
    const StagedContext &ctx;
    const VulStagedPipeline &pipe;
    VulStaticModuleInstance &mod = ctx.instance;
    const string base = stagedPrefix(pipe);
    const bool registered = !pipe.iregs.empty();

    string stageBase(size_t i) const { return base + std::to_string(i) + "_" + pipe.stages[i].name + "_"; }

    void wire(const string &name, const VulDebugLoc &loc) {
        mod.wires.push_back({name, {"bool", 0}, {name + " = false;\n"}, {loc}});
        mod.declaration_locs[name] = loc;
    }

    void reg(const string &name, const VulStageField &field, const string &trace) {
        VulStaticRegister r{};
        r.name = name;
        r.trace_path = trace;
        r.ports = 1;
        r.signature = field.signature;
        r.declaration_loc = field.declaration_loc;
        mod.declaration_locs[name] = field.declaration_loc;
        if (!field.reset_codelines.empty()) {
            auto lines = field.reset_codelines;
            for (auto &line : lines) if (!line.ends_with('\n')) line += '\n';
            auto tokens = tokenizeWithLibclang(joinLines(lines));
            vector<Replacement> edits;
            for (size_t i = 0; i < tokens.size(); ++i) {
                const string &id = tokens[i].spelling;
                if (member(tokens, i)) continue;
                if (id == field.name) edits.push_back({tokens[i].start, tokens[i].end, name});
            }
            auto reset = applyReplacementsWithDebug(lines, field.reset_codelines_debug, std::move(edits));
            // A return ends only this initializer. Both emitters must still
            // save the value and initialize the remaining registers.
            auto &body = r.reset_codelines;
            auto &debug = r.reset_codelines_debug;
            vulDebugAppendLine(body, debug, "auto __vul_sp_reset = [&]() {\n", field.declaration_loc);
            vulDebugAppendLines(body, debug, reset.lines, reset.debug);
            vulDebugAppendLine(body, debug, "}; __vul_sp_reset();\n", field.declaration_loc);
        }
        mod.registers.push_back(std::move(r));
    }

    void bit(const string &name, const VulDebugLoc &loc, const string &trace) {
        reg(name, VulStageField{name, "bool", loc, {}, {}, {"bool", 0}}, trace);
    }

    // The semantic pass has already bound and checked the allowed accesses.
    // Replace only unqualified uses (a struct member can have the same name).
    InlineCode behavior(const VulStage &stage, const map<string, string> &symbols) const {
        auto tokens = tokenizeWithLibclang(joinLines(stage.codelines));
        vector<Replacement> edits;
        for (size_t i = 0; i < tokens.size(); ++i) {
            if (member(tokens, i)) continue;
            const auto &token = tokens[i];
            if (auto it = symbols.find(token.spelling); it != symbols.end()) {
                edits.push_back({token.start, token.end, it->second});
            } else if (token.spelling == stage.name) {
                if (i + 4 >= tokens.size() || tokens[i+1].spelling != "." ||
                    tokens[i+3].spelling != "(" || tokens[i+4].spelling != ")")
                    throw VulException("E_SP_CONTROL: invalid use of stage " + stage.name);
                auto method = tokens[i+2].spelling;
                if (method == "isstalled") {
                    edits.push_back({token.start, tokens[i+4].end, "__vul_sp_blocked"});
                    i += 4;
                } else {
                    if ((method != "stall" && method != "flush") ||
                        i + 5 >= tokens.size() || tokens[i+5].spelling != ";")
                        throw VulException("E_SP_CONTROL: expected a stage control statement " + stage.name + "." + method);
                    // Consume the semicolon too, preserving an enclosing if/else.
                    edits.push_back({token.start, tokens[i+5].end, method == "stall" ?
                        string(stageStop) : "__vul_sp_flush = true;"});
                    i += 5;
                }
            }
        }
        return applyReplacementsWithDebug(stage.codelines, stage.codelines_debug, std::move(edits));
    }

    void stageTick(size_t i) {
        const auto &stage = pipe.stages[i];
        const auto &loc = stage.declaration_loc;
        const bool last = i + 1 == pipe.stages.size(), slot = i || registered;
        const auto &inputs = i ? pipe.stages[i-1].outputs : pipe.iregs;
        const auto &outputs = last ? pipe.oregs : stage.outputs;
        const string here = stageBase(i), older = last ? "" : stageBase(i+1);
        const string path = pipe.name + "." + stage.name + ".";
        const string kill = last ? "(!__vul_sp_rstn || " + base + "clear)" : older + "kill";
        if (slot) bit(here + "valid", loc, path + "valid");
        for (const string suffix : {"kill", "room", "keep"}) wire(here + suffix, loc);
        auto &tick = mod.tick_blocks.emplace_back();
        tick.staged_pipeline = pipe.name;
        tick.stage_name = stage.name;
        tick.declaration_loc = loc;
        auto emit = [&](const string &line) {
            vulDebugAppendLine(tick.codelines, tick.codelines_debug, line + "\n", loc);
        };
        emit("const bool __vul_sp_present = " + (slot ? here + "valid.get()" : "true") + ";");
        emit("const bool __vul_sp_kill = " + kill + ";");
        emit("const bool __vul_sp_eval = __vul_sp_present && !__vul_sp_kill;");
        emit("const bool __vul_sp_blocked = " + base + "hold" + (last ? "" : " || !" + older + "room") + ";");
        emit("bool __vul_sp_stop = false;");
        emit("bool __vul_sp_flush = false;");
        map<string, string> symbols;
        for (const auto &field : stage.states) {
            const string storage = here + "state_" + field.name;
            reg(storage, field, path + "state." + field.name);
            symbols[field.name] = storage;
        }
        for (const auto &field : inputs) {
            const string storage = i ? stageBase(i-1) + "out_" + field.name : base + "in_" + field.name;
            const string snapshot = "__vul_sp_read_" + field.name;
            emit("const " + field.signature.toString() + " " + snapshot + " = " + storage + ".get();");
            symbols[field.name] = snapshot;
        }
        for (const auto &field : outputs) {
            if (!last) reg(here + "out_" + field.name, field, path + "out." + field.name);
            const string work = "__vul_sp_work_" + field.name;
            // Bits on a discarded path are never committed. Every firing path
            // is checked for definite assignment before these temporaries exist.
            emit(field.signature.toString() + " " + work + " = {};");
            symbols[field.name] = work;
        }
        emit("auto __vul_sp_run = [&]() {");
        auto body = behavior(stage, symbols);
        vulDebugAppendLines(tick.codelines, tick.codelines_debug, body.lines, body.debug);
        emit("};");
        emit("if (__vul_sp_eval) __vul_sp_run();");
        emit("const bool __vul_sp_fire = __vul_sp_eval && !__vul_sp_blocked && !__vul_sp_stop;");
        emit(here + "room = !__vul_sp_present || __vul_sp_fire;");
        emit(here + "kill = __vul_sp_kill || __vul_sp_flush;");
        emit(here + "keep = __vul_sp_eval && !__vul_sp_fire;");
        for (const auto &field : stage.states)
            emit("if (!" + here + "keep) " + here + "state_" + field.name + ".resetnext();");
        for (const auto &field : outputs) {
            const string storage = last ? base + "result_" + field.name : here + "out_" + field.name;
            emit("if (__vul_sp_fire) " + storage + ".setnext(" + symbols.at(field.name) + ");");
        }
        // The incoming side is the unique writer of the consumer's occupancy.
        // 'keep' was computed by the consumer from its old item, even on kill.
        if (!last) emit(older + "valid.setnext(" + older + "keep || __vul_sp_fire);");
        else if (!pipe.ovalid.empty()) emit(base + "result_" + pipe.ovalid + ".setnext(__vul_sp_fire);");
        if (!i && registered)
            emit(base + "can_push = !" + here + "kill && !" + base + "hold && " + here + "room;");
    }

    void run() {
        const auto &loc = pipe.declaration_loc;
        wire(base + "hold", loc);
        wire(base + "clear", loc);
        for (const auto &input : pipe.iregs) reg(base + "in_" + input.name, input, input.name);
        for (const auto &output : pipe.oregs) reg(base + "result_" + output.name, output, output.name);
        if (!pipe.ovalid.empty()) bit(base + "result_" + pipe.ovalid, mod.declaration(pipe.ovalid), pipe.ovalid);
        for (size_t i = pipe.stages.size(); i-- > 0;) stageTick(i);
        if (!registered) return;
        wire(base + "can_push", loc);
        wire(base + "push", loc);
        auto &tick = mod.tick_blocks.emplace_back();
        tick.staged_pipeline = pipe.name;
        tick.stage_name = "__vul_sp_input";
        tick.declaration_loc = loc;
        tick.codelines = {stageBase(0) + "valid.setnext(" + stageBase(0) + "keep || " + base + "push);\n"};
        tick.codelines_debug = {loc};
    }
};
} // namespace

void lowerStagedPipelines(VulStaticModuleInstance &mod, const VulStaticBundleLib &globals,
                          const vector<string> &helpers, const string &library) {
    for (auto &child : mod.children) lowerStagedPipelines(*child, globals, helpers, library);
    if (mod.staged_pipelines.empty()) return;
    StagedContext ctx{mod, mod.connection_config, mergeStaticBundleLibs(globals, mod.local_bundles),
                      helpers, mod.requests, library};
    const ConcreteChildIndex children(mod);
    for (const auto &use : mod.child_service_uses) {
        if (ctx.ports.contains(use.alias_name)) continue;
        auto port = children.at(use.instance_name)->services.at(use.service_name);
        port.name = use.alias_name;
        port.port_dims = mod.child_service_shapes.at(port.name);
        port.is_arrayed = !port.port_dims.empty();
        port.array_size = 1;
        for (auto dim : port.port_dims) port.array_size *= dim;
        ctx.ports.emplace(use.alias_name, std::move(port));
    }
    std::set<ServiceEndpoint> used;
    for (auto &pipe : mod.staged_pipelines) {
        VulErrorContextGuard guard("STAGED_PIPELINE " + pipe.name + " at " + location(pipe.declaration_loc));
        bindFields(ctx, pipe);
        for (const auto &port : analyzeStagedPipeline(ctx, pipe)) {
            const auto &[name, slot] = port;
            if (!used.insert(port).second || mod.child_driven_ports.contains(name))
                throw VulException("E_SP_PORT: multiple drivers of " + name + "[" + std::to_string(slot) + "]");
            for (const auto &fixed : mod.pipelines)
                if (fixed.requests.contains(name))
                    throw VulException("E_SP_PORT: REQUEST reserved by PIPELINE " + fixed.name + ": " + name);
        }
    }
    lowerStagedInterfaces(ctx);
    for (const auto &pipe : mod.staged_pipelines) Lowering{ctx, pipe}.run();
}
} // namespace vulmodule::detail
