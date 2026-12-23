#include "module_handlers.hpp"
#include "apiinline/utils.hpp"
#include "declaration_args.hpp"
#include "type.h"
#include <algorithm>

namespace {
using namespace cppparse;

string location(const VulDebugLoc &loc) {
    return loc.file + ":" + std::to_string(loc.line) + ":" + std::to_string(loc.column);
}

string checkedName(const VCPPModuleContext &ctx, const MacroEntry &entry) {
    const auto &name = entry.args.at(0);
    if (!isValidIdentifier(name) || name.starts_with("__vul_"))
        throw VulException("E_SP_NAME: invalid " + entry.name + " name '" + name +
                           "' at " + location(ctx.toDebugLoc(entry.pos)));
    return name;
}

VulStageField field(const VCPPModuleContext &ctx, const MacroEntry &entry) {
    return {checkedName(ctx, entry), entry.args.at(1), ctx.toDebugLoc(entry.pos),
            entry.body, ctx.bodyDebugLocs(entry)};
}

// STATE is a declaration prefix followed by arbitrary C++ statements. Mask the
// prefix in place so even multiple declarations on one line retain their offsets.
VulStage parseStage(const VCPPModuleContext &ctx, const MacroEntry &entry) {
    VulStage stage{checkedName(ctx, entry), ctx.toDebugLoc(entry.pos)};
    VulErrorContextGuard guard("STAGE " + stage.name + " at " + location(stage.declaration_loc));
    if (!entry.has_body) throw VulException("E_SP_POS: STAGE requires a body");
    stage.codelines_debug = ctx.bodyDebugLocs(entry);
    string code;
    for (const auto &line : entry.body) code += line + "\n";
    const auto tokens = apiinline::tokenizeWithLibclang(code);
    auto position = [&](unsigned offset) {
        auto line = std::count(code.begin(), code.begin() + offset, '\n');
        auto pos = entry.body_pos.at(line);
        pos.column += offset - (code.rfind('\n', offset) + 1);
        return pos;
    };
    size_t i = 0;
    while (i + 1 < tokens.size() && tokens[i].spelling == "STATE" && tokens[i+1].spelling == "(") {
        auto pos = position(tokens[i].start);
        int end = apiinline::findMatching(tokens, i + 1, "(", ")");
        if (end < 0 || ++end >= tokens.size())
            throw VulException("E_SP_POS: expected STATE(name, type) with ';' or a reset block");
        if (tokens[end].spelling == "{") end = apiinline::findMatching(tokens, end, "{", "}");
        else if (tokens[end].spelling != ";") end = -1;
        if (end < 0) throw VulException("E_SP_POS: malformed STATE initializer");
        auto declaration = parseMacroFragment(apiinline::sourceBetween(code, tokens[i], tokens[end]), pos);
        stage.states.push_back(field(ctx, normalizeDeclaration(declaration, ctx.getOriginalPosition(pos))));
        for (auto j = tokens[i].start; j < tokens[end].end; ++j)
            if (code[j] != '\n') code[j] = ' ';
        i = end + 1;
    }
    for (; i + 1 < tokens.size(); ++i) {
        if (tokens[i+1].spelling != "(") continue;
        if (i && (tokens[i-1].spelling == "." || tokens[i-1].spelling == "->" ||
                  tokens[i-1].spelling == "::")) continue;
        const auto &kind = tokens[i].spelling;
        if (kind == "PIPEVAR" || kind == "STATE" || kind == "STAGE" || kind == "STAGED_PIPELINE") {
            auto id = i + 2 < tokens.size() ? tokens[i+2].spelling : "";
            throw VulException("E_SP_POS: misplaced " + kind + " " + id + " in " + stage.name +
                               " at " + location(ctx.toDebugLoc(position(tokens[i].start))));
        }
    }
    stage.codelines = apiinline::splitLinesKeepEnds(code);
    return stage;
}

// The specializer has already selected the declarations in source order.
void collect(const VCPPModuleContext &ctx, const MacroEntry &entry, VulStagedPipeline &pipe) {
    for (const auto &item : entry.selected_body) {
        VulErrorContextGuard guard(item.name + " at " + location(ctx.toDebugLoc(item.pos)));
        if (item.name == "STAGE") {
            pipe.stages.push_back(parseStage(ctx, item));
        } else if (item.name == "PIPEVAR") {
            if (pipe.stages.empty() || item.has_body)
                throw VulException("E_SP_POS: PIPEVAR " + item.args.at(0) +
                                   " requires two adjacent stages and no initializer");
            pipe.stages.back().outputs.push_back(field(ctx, item));
        } else throw VulException("E_SP_POS: expected STAGE or PIPEVAR, found " + item.name);
    }
}

class StagedHandler : public VCPPModuleHandler {
    string name() const override { return "STAGED_PIPELINE"; }
    void run(VCPPModuleContext &ctx, const MacroEntry &entry) override {
        VulStagedPipeline pipe{checkedName(ctx, entry), ctx.toDebugLoc(entry.pos)};
        VulErrorContextGuard guard(name() + " " + pipe.name + " at " + location(pipe.declaration_loc));
        if (ctx.is_global_header || !entry.has_body)
            throw VulException("E_SP_POS: STAGED_PIPELINE requires a module implementation body");
        ctx.declareName(pipe.name, name(), entry);
        for (size_t i = 1; i < entry.args.size(); ++i) {
            auto arg = parseMacroFragment(entry.args[i], entry.arg_pos.at(i));
            const auto kind = arg.name;
            if (kind != "IREG" && kind != "OREG" && kind != "OVALID")
                throw VulException("E_SP_POS: invalid endpoint " + kind);
            arg = normalizeDeclaration(arg, ctx.getOriginalPosition(arg.pos));
            if (arg.args.size() > 2 || (kind != "IREG" && arg.has_body))
                throw VulException("E_SP_POS: " + kind + " prohibits ports and output reset blocks");
            const auto id = checkedName(ctx, arg);
            if (ctx.local_names.contains(id))
                throw VulException("E_SP_NAME: duplicate endpoint " + id + " at " + location(ctx.toDebugLoc(arg.pos)));
            ctx.declareName(id, kind, arg);
            if (kind == "OVALID") {
                if (!pipe.ovalid.empty()) throw VulException("E_SP_NAME: multiple OVALID endpoints");
                pipe.ovalid = id;
            } else (kind == "IREG" ? pipe.iregs : pipe.oregs).push_back(field(ctx, arg));
        }
        // Disabled modules use a scratch context to validate endpoint syntax
        // only. No stage selection or adjacency constraints apply there.
        if (!ctx.binding) return;
        collect(ctx, entry, pipe);
        if (pipe.stages.empty()) throw VulException("E_SP_POS: expected at least one STAGE");
        auto &last = pipe.stages.back();
        if (!last.outputs.empty()) {
            const auto &orphan = last.outputs.front();
            throw VulException("E_SP_POS: PIPEVAR " + orphan.name + " after final stage " +
                               last.name + " at " + location(orphan.declaration_loc));
        }
        ctx.temp.staged_pipelines.push_back(std::move(pipe));
    }
};
}

void VCPPModuleHandlerRegistry::registerStagedHandlers() {
    register_handler(std::make_unique<StagedHandler>());
}
