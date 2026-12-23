// Copyright (c) 2026 Meng Chengzhen, in Shandong University
// Licensed under the Apache License, Version 2.0.

#include "staged.hpp"
#include "instance.hpp"
#include "apiinline/utils.hpp"
#include "port_shape.h"
#include "simgen/headers.hpp"

#include <clang/AST/ExprCXX.h>
#include <clang/Analysis/CFG.h>
#include <clang/Basic/DiagnosticSema.h>
#include <clang/Frontend/ASTUnit.h>
#include <clang/Lex/Lexer.h>
#include <clang/Tooling/Tooling.h>
#include <algorithm>
#include <deque>
#include <filesystem>
#include <optional>
#include <set>

namespace vulmodule::detail {
namespace {
using namespace clang;
using std::to_string;
using Names = std::set<string>;

string location(const VulDebugLoc &loc) {
    return loc.file + ":" + to_string(loc.line) + ":" + to_string(std::max(1U, loc.column));
}

// Bind each stage to a separate function. Provide non-const lvalues in the
// analysis TU so even illegal writes and RESP uses have a well-typed AST.
// An inaccessible symbol is a diagnostic placeholder only. An unrelated
// boundary reusing its spelling never shares a declaration or a write set.
enum class Role { Input, Output, State, Control, Hidden, OtherControl };
struct Symbol {
    Role role;
    string type;
    const VulStageField *field;
    string origin;
};

struct Scope {
    const VulStagedPipeline &pipe;
    const VulStage &stage;
    std::map<string, Symbol> symbols;
    Names leaves;
    unsigned firstLine = 0;
    unsigned firstOffset = 0;

    Scope(const StagedContext &ctx, const VulStagedPipeline &pipe, size_t index)
        : pipe(pipe), stage(pipe.stages[index]) {
        auto fields = [&](const auto &members, Role role, const string &origin, bool state = false) {
            for (const auto &f : members) {
                auto type = f.signature.toString();
                if (state) type = "__vul_state<" + type + ">";
                if (role == Role::Output) {
                    vector<FlatField> flat;
                    uint32_t width = 0;
                    flatten_type_signature(f.signature, ctx.local_config_library, f.name, width, flat);
                    for (const auto &leaf : flat) leaves.insert(leaf.name);
                }
                if (role != Role::Hidden || !symbols.contains(f.name))
                    symbols[f.name] = {role, type, &f, origin};
            }
        };
        auto control = [&](const string &name, Role role) {
            symbols[name] = {role, "__vul_control", nullptr, {}};
        };
        control(pipe.name, Role::OtherControl);
        if (!pipe.ovalid.empty()) symbols[pipe.ovalid] = {Role::Hidden, "bool", nullptr, "OVALID"};
        fields(pipe.iregs, index == 0 ? Role::Input : Role::Hidden, "IREG");
        fields(pipe.oregs, index + 1 == pipe.stages.size() ? Role::Output : Role::Hidden, "OREG");
        for (size_t i = 0; i < pipe.stages.size(); ++i) {
            const auto &s = pipe.stages[i];
            control(s.name, i == index ? Role::Control : Role::OtherControl);
            bool local = i == index;
            fields(s.states, local ? Role::State : Role::Hidden, "STATE of " + s.name, true);
            if (!s.outputs.empty())
                fields(s.outputs, local ? Role::Output : i + 1 == index ? Role::Input : Role::Hidden,
                       s.name + " -> " + pipe.stages.at(i + 1).name);
        }
    }

    [[noreturn]] void fail(string code, unsigned line, unsigned col, string message, string name = {}) const {
        auto loc = stage.declaration_loc;
        if (line >= firstLine && line - firstLine < stage.codelines_debug.size()) {
            loc = stage.codelines_debug[line - firstLine];
            loc.column = std::max(1U, loc.column) + std::max(col, 1U) - 1;
        }
        auto it = symbols.find(name.substr(0, name.find_first_of(".[")));
        if (!name.empty()) message += " '" + name + "'";
        if (it != symbols.end() && it->second.field)
            message += " (" + it->second.origin + ", declared at " + location(it->second.field->declaration_loc) + ")";
        throw VulException(code + ": " + location(loc) + " " + pipe.name + "." + stage.name + ": " + message);
    }
};

struct Diagnostics : DiagnosticConsumer {
    string error;
    unsigned id = 0, line = 0, column = 0;
    void HandleDiagnostic(DiagnosticsEngine::Level level, const Diagnostic &d) override {
        if (level < DiagnosticsEngine::Error || !error.empty()) return;
        id = d.getID();
        llvm::SmallString<128> buf;
        d.FormatDiagnostic(buf);
        error = buf.str().str();
        if (d.hasSourceManager() && d.getLocation().isValid()) {
            const auto &sm = d.getSourceManager();
            line = sm.getExpansionLineNumber(d.getLocation());
            column = sm.getExpansionColumnNumber(d.getLocation());
        }
    }
};

struct Reset {
    const Scope &scope;
    const VulStageField &field;
    unsigned firstLine;

    [[noreturn]] void fail(unsigned line, unsigned column, string message) const {
        auto loc = field.declaration_loc;
        if (line >= firstLine && line - firstLine < field.reset_codelines_debug.size()) {
            loc = field.reset_codelines_debug[line - firstLine];
            loc.column = std::max(1U, loc.column) + std::max(column, 1U) - 1;
        }
        throw VulException("E_SP_SCOPE: " + location(loc) + " " + scope.pipe.name + "." + scope.stage.name +
                           ": reset of '" + field.name + "': " + message);
    }
};

std::unique_ptr<ASTUnit> parseStages(const StagedContext &ctx, vector<Scope> &scopes,
                                     vector<Reset> &resets, Diagnostics &diag) {
    string source = "#include <fixint.hpp>\nnamespace __vul_bind {\n";
    auto append = [&](const vector<string> &lines) {
        for (const auto &line : lines) {
            source += line;
            if (!line.ends_with('\n')) source += '\n';
        }
    };
    for (const auto &[name, value] : ctx.local_config_lib)
        source += "constexpr int64_t " + name + " = " + to_string(value) + ";\n";
    for (const auto &bundle : ctx.local_config_library) append(simgen::genStaticBundle(bundle));
    append(ctx.global_helpers);
    append(ctx.instance.helper_codes);

    // Resets see static parameters, types, pure helpers and their own zeroed
    // value. In particular, declare ports only *after* these functions.
    auto reset = [&](const Scope &scope, const VulStageField &field) {
        if (field.reset_codelines.empty()) return;
        source += "void __vul_reset_" + to_string(resets.size()) + "(" +
                  field.signature.toString() + " &" + field.name + ") {\n";
        unsigned line = 1 + std::count(source.begin(), source.end(), '\n');
        resets.push_back({scope, field, line});
        append(field.reset_codelines);
        source += "}\n";
    };
    for (const auto &f : scopes.front().pipe.iregs) reset(scopes.front(), f);
    for (const auto &scope : scopes)
        for (const auto &f : scope.stage.states) reset(scope, f);
    source += R"(
struct __vul_control { bool isstalled(); void stall(); void flush(); };
template<class T> struct __vul_state { T get(); void setnext(const T &); };
)";
    for (const auto &[name, port] : ctx.ports) {
        if (port.is_arrayed) {
            source += portArrayType(port.returnType(), port.port_dims) + " " + name +
                      "(" + portBulkArguments(port) + ");\n";
            source += "template<";
            for (size_t i = 0; i < port.port_dims.size(); ++i)
                source += i ? ", uint32_t" : "uint32_t";
            source += "> ";
        }
        source += port.returnType() + " " + name + "(" + port.signatureArgTypeOnly() + ");\n";
    }
    for (size_t i = 0; i < scopes.size(); ++i) {
        auto &scope = scopes[i];
        source += "void __vul_stage_" + to_string(i) + "(";
        for (const auto &[name, sym] : scope.symbols) {
            if (source.back() != '(') source += ", ";
            source += sym.type + " &" + name;
        }
        source += ") {{\n";
        scope.firstLine = 1 + std::count(source.begin(), source.end(), '\n');
        scope.firstOffset = source.size();
        append(scope.stage.codelines);
        source += "}}\n";
    }
    source += "}\n";
    vector<string> args{"-std=c++20", "-w", "-fno-spell-checking"};
    if (!ctx.library.empty()) args.push_back("-I" + ctx.library);
    else {
        std::error_code ec;
        auto exe = std::filesystem::read_symlink("/proc/self/exe", ec);
        args.push_back("-I./vullib");
        if (!ec) args.push_back("-I" + (exe.parent_path() / "vullib").string());
    }
    return tooling::buildASTFromCodeWithArgs(source, args,
        "__vul_stages.cpp", "clang++-18", std::make_shared<PCHContainerOperations>(),
        tooling::getClangStripDependencyFileAdjuster(), {}, &diag);
}

const Expr *strip(const Expr *e) {
    while (e) {
        e = e->IgnoreParenImpCasts();
        if (auto *c = dyn_cast<ExprWithCleanups>(e)) e = c->getSubExpr();
        else if (auto *t = dyn_cast<MaterializeTemporaryExpr>(e)) e = t->getSubExpr();
        else if (auto *b = dyn_cast<CXXBindTemporaryExpr>(e)) e = b->getSubExpr();
        else break;
    }
    return e;
}

// A visible const-reference signature alone is insufficient: the callee
// could take an address or cast away const. Inspect user definitions and
// their transitive calls, relying on constexpr operations in runtime headers.
struct LocalComputation {
    const SourceManager &sources;
    std::set<const FunctionDecl *> seen;

    bool local(const FunctionDecl *fn) {
        if (!fn || fn->getReturnType()->isPointerType() || fn->getReturnType()->isReferenceType())
            return false;
        if (!sources.isWrittenInMainFile(fn->getLocation())) return fn->isConstexpr();
        if (!fn->hasBody()) return false;
        return !seen.insert(fn).second || !unsafe(fn->getBody());
    }

    const Stmt *unsafe(const Stmt *s) {
        if (!s) return nullptr;
        if (auto *ref = dyn_cast<DeclRefExpr>(s))
            if (auto *v = dyn_cast<VarDecl>(ref->getDecl()); v && v->hasGlobalStorage() && !v->isConstexpr())
                return s;
        if (auto *call = dyn_cast<CallExpr>(s)) {
            auto *fn = call->getDirectCallee();
            // The reference returned by a standard aggregate assignment
            // refers to the destination object already checked in this tree.
            if (!fn) return s;
            if (!fn->isImplicit() && (sources.isWrittenInMainFile(fn->getLocation()) ?
                                      !local(fn) : !fn->isConstexpr())) return s;
        }
        if (auto *op = dyn_cast<UnaryOperator>(s); op && op->getOpcode() == UO_AddrOf) return s;
        if (auto *cast = dyn_cast<ExplicitCastExpr>(s); cast && (cast->isGLValue() || cast->getType()->isPointerType()))
            return s;
        if (isa<LambdaExpr>(s)) return s;
        for (auto *child : s->children())
            if (auto *bad = unsafe(child)) return bad;
        return nullptr;
    }
};

// Effects are attached to the exact AST nodes the CFG builder will visit.
// A handshake invalidates every targeted leaf until the true edge is taken.
struct Effect {
    // A bulk request returns one acceptance bit per port coordinate. Map
    // each RESP leaf to that coordinate, excluding any array in the payload.
    std::map<string, string> fields;
    Names ports; // A closure invocation can consume multiple request ports.
    bool handshake = false;
    bool stop = false;
};

// The general CFG conservatively admits a backedge for "i < 1". Prove the
// first two tests of a conventional counting loop when the body cannot
// modify its index. Wider loops still use normal fixed-point analysis.
struct LoopTests {
    bool first, second;
};

std::optional<LoopTests> countingLoop(const ForStmt &loop, ASTContext &ast,
                                      const std::set<const VarDecl *> &mutated) {
    auto *init = dyn_cast_or_null<DeclStmt>(loop.getInit());
    if (!init || !init->isSingleDecl()) return {};
    auto *index = dyn_cast<VarDecl>(init->getSingleDecl());
    auto *test = dyn_cast_or_null<BinaryOperator>(strip(loop.getCond()));
    auto *step = dyn_cast_or_null<UnaryOperator>(strip(loop.getInc()));
    if (!index || !index->hasInit() || !index->getType()->isIntegerType() || mutated.contains(index) ||
        !test || !test->isComparisonOp() || !step || !step->isIncrementDecrementOp()) return {};
    auto isIndex = [&](const Expr *e) {
        auto *r = dyn_cast<DeclRefExpr>(strip(e));
        return r && r->getDecl() == index;
    };
    if (!isIndex(test->getLHS()) || !isIndex(step->getSubExpr())) return {};
    auto start = index->getInit()->getIntegerConstantExpr(ast);
    auto bound = test->getRHS()->getIntegerConstantExpr(ast);
    if (!start || !bound) return {};
    auto compare = [&] {
        auto v = start->extOrTrunc(bound->getBitWidth());
        v.setIsUnsigned(bound->isUnsigned());
        switch (test->getOpcode()) {
        case BO_LT: return v < *bound;
        case BO_LE: return v <= *bound;
        case BO_GT: return v > *bound;
        case BO_GE: return v >= *bound;
        case BO_EQ: return v == *bound;
        case BO_NE: return v != *bound;
        default: return true;
        }
    };
    const bool first = compare();
    if (step->isIncrementOp()) ++*start;
    else --*start;
    return LoopTests{first, compare()};
}

struct StageAnalysis {
    const StagedContext &ctx;
    const Scope &scope;
    ASTContext &ast;
    const FunctionDecl &fn;
    std::set<ServiceEndpoint> &used;
    std::set<ServiceEndpoint> stagePorts;
    mutable Names blockedRequests;
    std::map<const Stmt *, Effect> effects;
    std::set<const Expr *> blockedQueries;
    std::set<const VarDecl *> mutated;
    std::map<const Stmt *, LoopTests> loopTests;
    std::map<const CXXRecordDecl *, Names> lambdaPorts;
    vector<apiinline::Replacement> edits;
    std::map<unsigned, string> insertions;

    // Do not ask the scheduler and emitters to resolve local constexpr names
    // a second time. Preserve line breaks for all subsequent source mappings.
    void replace(SourceRange range, string value, bool statement = false) {
        const auto &sm = ast.getSourceManager();
        auto last = range.getEnd();
        if (statement) {
            auto next = Lexer::findNextToken(last, sm, ast.getLangOpts());
            if (next && next->is(tok::semi)) last = next->getLocation();
        }
        const auto begin = sm.getFileOffset(range.getBegin());
        const auto end = sm.getFileOffset(Lexer::getLocForEndOfToken(last, 0, sm, ast.getLangOpts()));
        auto original = sm.getBufferData(sm.getMainFileID()).slice(begin, end);
        value.append(original.count('\n'), '\n');
        edits.push_back({begin - scope.firstOffset, end - scope.firstOffset, std::move(value)});
    }

    // RTL lowering expects declarations to be ordinary statements. Keep
    // their scope around the whole if (including else), and keep nested
    // edits on the initializer, condition and both bodies independent.
    void lowerIf(const IfStmt &branch, const string &constant = {}) {
        auto *var = branch.getConditionVariable();
        bool scoped = var || branch.getInit();
        if (scoped || !constant.empty())
            replace({branch.getIfLoc(), branch.getLParenLoc()}, scoped ? "{ " : "if (");
        if (!var && !constant.empty()) replace(branch.getCond()->getSourceRange(), constant);
        if (!scoped) return;
        const auto &sm = ast.getSourceManager();
        const auto &lang = ast.getLangOpts();
        auto offset = [&](SourceLocation loc) { return sm.getFileOffset(loc) - scope.firstOffset; };
        if (var) {
            auto condition = constant.empty() ? var->getNameAsString() : constant;
            replace(branch.getRParenLoc(), "; if (" + condition + ")");
        } else {
            insertions[offset(branch.getCond()->getBeginLoc())] += "if (";
        }
        auto last = branch.getEndLoc();
        if (auto semi = Lexer::findNextToken(last, sm, lang); semi && semi->is(tok::semi))
            last = semi->getLocation();
        insertions[offset(Lexer::getLocForEndOfToken(last, 0, sm, lang))] += " }";
    }

    [[noreturn]] void fail(string code, const Stmt *site, string message, string name = {}) const {
        auto pos = site->getBeginLoc();
        const auto &sm = ast.getSourceManager();
        scope.fail(code, sm.getExpansionLineNumber(pos), sm.getExpansionColumnNumber(pos), message, name);
    }

    const Symbol *binding(const ValueDecl *decl) const {
        if (!isa<ParmVarDecl>(decl) || decl->getDeclContext() != &fn) return nullptr;
        return &scope.symbols.at(decl->getNameAsString());
    }

    void visible(const Symbol &sym, const Stmt *site, const string &name) const {
        if (sym.role == Role::Hidden)
            fail("E_SP_SCOPE", site, "not visible in this stage", name);
        if (sym.role == Role::OtherControl)
            fail("E_SP_CONTROL", site, "expected this stage's control object, got", name);
    }

    // Alias checks also cover compound lvalues such as a conditional returning
    // a reference. Taking the address of a copy in a normal local is harmless.
    void escape(const Stmt *s) {
        if (!s) return;
        if (auto *r = dyn_cast<DeclRefExpr>(s)) {
            if (auto *sym = binding(r->getDecl())) {
                auto name = r->getDecl()->getNameAsString();
                visible(*sym, r, name);
                fail("E_SP_ESCAPE", r, "cannot prove a non-escaping value use of", name);
            }
            if (auto *v = dyn_cast<VarDecl>(r->getDecl())) mutated.insert(v);
        }
        for (auto *child : s->children()) escape(child);
    }

    struct Access {
        const Symbol *symbol;
        string path;
    };

    std::optional<Access> access(const Expr *expr) const {
        auto *e = strip(expr);
        if (!e) return {};
        if (auto *r = dyn_cast<DeclRefExpr>(e)) {
            if (auto *sym = binding(r->getDecl())) return Access{sym, r->getDecl()->getNameAsString()};
        } else if (auto *m = dyn_cast<MemberExpr>(e)) {
            if (auto a = access(m->getBase())) {
                a->path += "." + m->getMemberDecl()->getNameAsString();
                return a;
            }
        } else if (auto *op = dyn_cast<CXXOperatorCallExpr>(e); op && op->getOperator() == OO_Subscript) {
            if (auto a = access(op->getArg(0))) {
                auto index = op->getArg(1)->getIntegerConstantExpr(ast);
                a->path += index ? "[" + to_string(index->getLimitedValue()) + "]" : "[?]";
                return a;
            }
        }
        return {};
    }

    // Follow only the object being modified, not variables used by its
    // index. A changed acceptance bit can no longer prove a RESP.
    void mutateObject(const Expr *lhs) {
        auto *e = strip(lhs);
        while (e) {
            if (auto *m = dyn_cast<MemberExpr>(e)) e = strip(m->getBase());
            else if (auto *op = dyn_cast<CXXOperatorCallExpr>(e); op && op->getOperator() == OO_Subscript)
                e = strip(op->getArg(0));
            else if (auto *call = dyn_cast<CXXMemberCallExpr>(e))
                e = strip(call->getImplicitObjectArgument());
            else break;
        }
        if (auto *r = dyn_cast_or_null<DeclRefExpr>(e)) {
            if (auto *sym = binding(r->getDecl()); sym && sym->role == Role::State)
                fail("E_SP_CONTROL", lhs, "write STATE only through setnext", r->getDecl()->getNameAsString());
            if (auto *v = dyn_cast<VarDecl>(r->getDecl())) mutated.insert(v);
        }
    }

    void write(const Stmt *site, const Expr *lhs, bool pure, size_t rank = 0) {
        auto target = access(lhs);
        auto *e = strip(lhs);
        // A mutable Int.at()/pick() view is still a write to its parent.
        // Individual bit and slice updates are not full output definitions.
        if (!target) {
            if (auto *call = dyn_cast<CXXMemberCallExpr>(e)) {
                target = access(call->getImplicitObjectArgument());
                pure = false;
            } else if (auto *choose = dyn_cast<ConditionalOperator>(e)) {
                visit(choose->getCond());
                write(site, choose->getTrueExpr(), false);
                return write(site, choose->getFalseExpr(), false);
            }
        }
        if (!target) {
            mutateObject(lhs);
            visit(lhs);
            return;
        }
        const auto &[sym, path] = *target;
        visible(*sym, lhs, path);
        if (sym->role == Role::Input)
            fail("E_SP_IN", lhs, "write to read-only input", path);
        if (sym->role != Role::Output)
            fail("E_SP_CONTROL", lhs, "not a stage output", path);
        if (!pure)
            fail("E_SP_OUT", lhs, "output assignment must be a standalone pure write to", path);
        bool found = false;
        for (const auto &leaf : scope.leaves) {
            if (leaf == path || leaf.starts_with(path + ".") || leaf.starts_with(path + "[")) {
                size_t end = path.size();
                for (size_t i = 0; i < rank; ++i) {
                    auto close = leaf.find(']', end);
                    if (close == string::npos || leaf[end] != '[')
                        fail("E_SP_OUT", lhs, "cannot determine bulk RESP coordinate for", leaf);
                    end = close + 1;
                }
                if (!effects[site].fields.emplace(leaf, leaf.substr(path.size(), end - path.size())).second)
                    fail("E_SP_ESCAPE", lhs, "aliased RESP parameters write", leaf);
                found = true;
            }
        }
        if (!found)
            fail("E_SP_OUT", lhs, "assign a whole output or a statically selected field of", path);
    }

    void request(const CallExpr *call, const FunctionDecl &callee, const VulStaticReqServ &port) {
        auto name = callee.getNameAsString();
        string coords;
        if (auto *args = callee.getTemplateSpecializationArgs()) {
            for (const auto &arg : args->asArray()) {
                if (arg.getKind() != TemplateArgument::Integral)
                    fail("E_SP_PORT", call, "expected a constant request coordinate for", name);
                if (!coords.empty()) coords += ",";
                coords += to_string(arg.getAsIntegral().getLimitedValue());
            }
            auto *ref = dyn_cast<DeclRefExpr>(strip(call->getCallee()));
            if (!ref || !ref->hasExplicitTemplateArgs()) fail("E_SP_PORT", call, "invalid request", name);
            replace({ref->getLAngleLoc(), ref->getRAngleLoc()}, "<" + coords + ">");
        }
        if (call->getNumArgs() != port.param_order.size())
            fail("E_SP_PORT", call, "wrong argument count for", name);
        for (unsigned i = 0; i < call->getNumArgs(); ++i) {
            if (port.param_order[i].kind == VulReqServParamKind::Resp)
                write(call, call->getArg(i), true, coords.empty() ? port.port_dims.size() : 0);
            else visit(call->getArg(i));
        }
        effects[call].handshake = port.has_handshake;
        vector<uint32_t> slots;
        try {
            slots = portCallSlots(port.port_dims, coords, ctx.local_config_lib);
        } catch (const VulException &e) {
            fail("E_SP_PORT", call, e.getError().msg, name);
        }
        for (auto slot : slots) {
            // Different stages may run concurrently. Within one stage the
            // CFG below checks attempts on every path, including stalled paths.
            if (stagePorts.emplace(name, slot).second && !used.emplace(name, slot).second)
                fail("E_SP_PORT", call, "request already driven by another stage", name + "[" + to_string(slot) + "]");
            effects[call].ports.insert(name + "[" + to_string(slot) + "]");
        }
    }

    bool member(const CXXMemberCallExpr *call, bool statement) {
        auto receiver = access(call->getImplicitObjectArgument());
        if (!receiver) return false;
        const auto &[sym, name] = *receiver;
        visible(*sym, call, name);
        auto *method = call->getMethodDecl();
        string op = method ? method->getNameAsString() : "";
        if (sym->role == Role::Control) {
            if (op == "isstalled") blockedQueries.insert(call);
            else if (!statement || (op != "stall" && op != "flush"))
                fail("E_SP_CONTROL", call, "control transfer must be a standalone statement on", name);
            else if (op == "stall") effects[call].stop = true;
            return true;
        }
        if (sym->role == Role::State) {
            if (op == "setnext") {
                effects[call].ports.insert(name);
                visit(call->getArg(0));
            } else if (op != "get") fail("E_SP_CONTROL", call, "invalid STATE operation on", name);
            return true;
        }
        if (sym->role == Role::Output) fail("E_SP_OUT", call, "read of write-only output", name);
        if (method && !method->isConst() && call->getType()->isVoidType())
            fail("E_SP_IN", call, "mutating method on read-only input", name);
        return false;
    }

    void visit(const Stmt *s, bool statement = false);
    Names checkFlow(bool blocked, const FunctionDecl *closure = nullptr) const;

    // The children of an ordinary call/operation may be evaluated in either
    // order. The call's own RESP writes happen after its arguments.
    Names checkOrder(const Stmt *s) const {
        bool unordered = isa<CallExpr>(s);
        if (auto *op = dyn_cast<BinaryOperator>(s))
            unordered = !op->isLogicalOp() && !op->isAssignmentOp() && op->getOpcode() != BO_Comma;
        Names writes;
        for (auto *child : s->children()) {
            if (!child) continue;
            for (const auto &name : checkOrder(child))
                if (!writes.insert(name).second && unordered)
                    fail("E_SP_OUT", s, "unsequenced writes to", name);
        }
        if (auto it = effects.find(s); it != effects.end())
            for (const auto &[name, slot] : it->second.fields) writes.insert(name);
        return writes;
    }
};

void StageAnalysis::visit(const Stmt *s, bool statement) {
    if (!s) return;
    if (auto *e = dyn_cast<Expr>(s); e && strip(e) != e)
        return visit(strip(e), statement);
    if (auto *r = dyn_cast<DeclRefExpr>(s)) {
        string name = r->getDecl()->getNameAsString();
        if (auto *sym = binding(r->getDecl())) {
            visible(*sym, s, name);
            if (sym->role == Role::Output) fail("E_SP_OUT", r, "read of write-only output", name);
            if (sym->role != Role::Input) fail("E_SP_CONTROL", r, "expected a direct method call on", name);
        } else if (isa<FunctionDecl>(r->getDecl()) && ctx.ports.contains(name)) {
            fail("E_SP_PORT", r, "expected a direct request call", name);
        }
        return;
    }
    if (auto *decls = dyn_cast<DeclStmt>(s)) {
        for (auto *decl : decls->decls()) {
            auto *v = dyn_cast<VarDecl>(decl);
            if (!v) continue;
            auto name = v->getNameAsString();
            auto it = scope.symbols.find(name);
            if (ctx.ports.contains(name) || (it != scope.symbols.end() && it->second.role != Role::Hidden))
                fail("E_SP_NAME", s, "local declaration shadows", name);
            if (v->hasGlobalStorage() && !v->isConstexpr())
                fail("E_SP_SCOPE", s, "persistent locals are not allowed; declare STATE for", name);
            if (v->getType()->isReferenceType() || v->getType()->isPointerType())
                escape(v->getInit());
            // A by-value proxy (such as a writable Int slice) can contain a
            // reference just as a C++ reference declaration can. Lambda
            // captures are checked separately at the LambdaExpr.
            if (auto *record = v->getType()->getAsCXXRecordDecl();
                record && record->hasDefinition() && !record->isLambda())
                for (auto *field : record->fields())
                    if (field->getType()->isReferenceType() || field->getType()->isPointerType())
                        escape(v->getInit());
            visit(v->getInit());
        }
        return;
    }
    if (auto *branch = dyn_cast<IfStmt>(s)) {
        visit(branch->getInit());
        visit(branch->getConditionVariableDeclStmt());
        visit(branch->getCond());
        if (branch->isConstexpr()) {
            if (auto selected = branch->getNondiscardedCase(ast)) {
                bool taken = *selected == branch->getThen();
                auto *discard = taken ? branch->getElse() : branch->getThen();
                // Keep the statement shape (including dangling-else binding),
                // but leave no references to inactive ports or controls.
                lowerIf(*branch, taken ? "true" : "false");
                if (discard) replace(discard->getSourceRange(), "{}", true);
                return visit(*selected, true);
            }
        }
        lowerIf(*branch);
        visit(branch->getThen(), true);
        visit(branch->getElse(), true);
        return;
    }
    if (auto *loop = dyn_cast<ForStmt>(s)) {
        visit(loop->getInit());
        visit(loop->getConditionVariableDeclStmt());
        visit(loop->getCond());
        visit(loop->getBody(), true);
        if (auto tests = countingLoop(*loop, ast, mutated)) loopTests.emplace(loop, *tests);
        visit(loop->getInc());
        return;
    }
    if (auto *op = dyn_cast<BinaryOperator>(s); op && op->isAssignmentOp()) {
        visit(op->getRHS());
        return write(op, op->getLHS(), statement && op->getOpcode() == BO_Assign);
    }
    if (auto *op = dyn_cast<UnaryOperator>(s)) {
        if (op->isIncrementDecrementOp()) return write(op, op->getSubExpr(), false);
        if (op->getOpcode() == UO_AddrOf) escape(op->getSubExpr());
    }
    if (auto *cast = dyn_cast<ExplicitCastExpr>(s))
        if (cast->isGLValue() || cast->getType()->isPointerType()) escape(cast->getSubExpr());
    if (auto *lambda = dyn_cast<LambdaExpr>(s)) {
        for (auto *init : lambda->capture_inits()) {
            escape(init);
            visit(init);
        }
        for (const auto &cap : lambda->captures())
            if (cap.capturesVariable() && binding(cap.getCapturedVar()))
                fail("E_SP_ESCAPE", s, "capture of stage object", cap.getCapturedVar()->getNameAsString());
        // Captures execute at construction, the body at each invocation.
        // Check loops inside the body and charge the caller for reachable
        // requests only. Locals declared inside the lambda are not captures.
        const auto before = effects.size();
        visit(lambda->getBody());
        if (effects.size() != before)
            lambdaPorts[lambda->getLambdaClass()] = checkFlow(false, lambda->getCallOperator());
        return;
    }
    if (auto *op = dyn_cast<CXXOperatorCallExpr>(s)) {
        auto kind = op->getOperator();
        if (op->isAssignmentOp() || kind == OO_PlusPlus || kind == OO_MinusMinus) {
            if (op->getNumArgs() > 1) visit(op->getArg(1));
            return write(op, op->getArg(0), statement && kind == OO_Equal);
        }
        if (kind == OO_Amp && op->getNumArgs() == 1) escape(op->getArg(0));
    }
    if (auto *call = dyn_cast<CallExpr>(s)) {
        if (auto *m = dyn_cast<CXXMemberCallExpr>(call)) {
            if (member(m, statement)) return;
            if (auto *method = m->getMethodDecl(); method && !method->isConst() &&
                (m->getType()->isVoidType() || m->getType()->isPointerType()))
                mutateObject(m->getImplicitObjectArgument());
            visit(m->getImplicitObjectArgument());
        }
        const auto *fn = call->getDirectCallee();
        if (!fn) fail("E_SP_ESCAPE", call, "indirect or unresolved call in stage");
        auto port = ctx.ports.find(fn->getNameAsString());
        if (port != ctx.ports.end() && !isa<CXXMethodDecl>(fn))
            return request(call, *fn, port->second);
        const bool methodOp = isa<CXXMethodDecl>(fn) && isa<CXXOperatorCallExpr>(call);
        for (unsigned i = 0; i < call->getNumArgs(); ++i) {
            auto *arg = call->getArg(i);
            if (i >= methodOp && i - methodOp < fn->getNumParams()) {
                auto type = fn->getParamDecl(i - methodOp)->getType();
                if (type->isReferenceType() && (!type.getNonReferenceType().isConstQualified() ||
                    !LocalComputation{ast.getSourceManager()}.local(fn))) escape(arg);
            }
            visit(arg);
        }
        if (auto *method = dyn_cast<CXXMethodDecl>(fn)) {
            auto it = lambdaPorts.find(method->getParent());
            if (it != lambdaPorts.end() && !it->second.empty())
                effects[call].ports = it->second;
        }
        return;
    }
    if (isa<RecoveryExpr>(s)) escape(s);
    for (const Stmt *child : s->children()) {
        bool body = isa<CompoundStmt, LabelStmt, SwitchCase>(s);
        if (auto *loop = dyn_cast<WhileStmt>(s)) body = loop->getBody() == child;
        if (auto *loop = dyn_cast<DoStmt>(s)) body = loop->getBody() == child;
        visit(child, body);
    }
}

struct Flow {
    Names defined, occupied;
    // Most recent possibly rejected writer. Only a successful edge of this
    // exact call can restore the definition. Never reuse a pre-call default.
    std::map<string, const Stmt *> pending;

    bool merge(const Flow &other) {
        const auto size = defined.size() + pending.size();
        std::erase_if(defined, [&](const auto &s) { return !other.defined.contains(s); });
        std::erase_if(pending, [&](const auto &entry) {
            auto it = other.pending.find(entry.first);
            return it == other.pending.end() || it->second != entry.second;
        });
        const auto before = occupied.size();
        occupied.insert(other.occupied.begin(), other.occupied.end());
        return size != defined.size() + pending.size() || before != occupied.size();
    }
};

// Check must-definitions with blocked=false. Also run the true case for
// STATE writes and request attempts, observable on a non-advancing path.
Names StageAnalysis::checkFlow(bool blocked, const FunctionDecl *closure) const {
    CFG::BuildOptions opts;
    opts.setAllAlwaysAdd();
    const auto *function = closure ? closure : &fn;
    auto cfg = CFG::buildCFG(function, function->getBody(), &ast, opts);
    if (!cfg) fail("E_SP_DEF", function->getBody(), "cannot determine the stage's advancing paths");
    Names consumed;
    std::map<const CFGBlock *, Flow> incoming;
    std::deque<const CFGBlock *> queue{&cfg->getEntry()};
    incoming.emplace(queue.front(), Flow{});
    auto feasible = [&](Flow &flow, const Expr *cond, bool truth) {
        auto *e = strip(cond);
        string slot;
        while (e) {
            if (auto *list = dyn_cast<InitListExpr>(e); list && list->getNumInits() == 1 &&
                list->getType()->isBooleanType()) {
                e = strip(list->getInit(0));
                continue;
            }
            if (auto *copy = dyn_cast<CXXConstructExpr>(e); copy && !slot.empty() &&
                copy->getNumArgs() == 1 && copy->getConstructor()->isCopyOrMoveConstructor() &&
                copy->getConstructor()->isTrivial()) {
                e = strip(copy->getArg(0));
                continue;
            }
            if (auto *neg = dyn_cast<UnaryOperator>(e); neg && neg->getOpcode() == UO_LNot) {
                truth = !truth;
                e = strip(neg->getSubExpr());
                continue;
            }
            if (auto *op = dyn_cast<BinaryOperator>(e); op && op->isEqualityOp()) {
                const Expr *lhs = strip(op->getLHS()), *rhs = strip(op->getRHS());
                auto value = rhs->getIntegerConstantExpr(ast);
                if (!value) {
                    std::swap(lhs, rhs);
                    value = rhs->getIntegerConstantExpr(ast);
                }
                if (value && value->getLimitedValue() <= 1 && lhs->getType()->isBooleanType()) {
                    if (value->isZero() == (op->getOpcode() == BO_EQ)) truth = !truth;
                    e = lhs;
                    continue;
                }
            }
            if (auto *op = dyn_cast<CXXOperatorCallExpr>(e); op && op->getOperator() == OO_Subscript) {
                auto index = op->getArg(1)->getIntegerConstantExpr(ast);
                if (!index) break;
                slot = "[" + to_string(index->getLimitedValue()) + "]" + slot;
                e = strip(op->getArg(0));
                continue;
            }
            if (auto *r = dyn_cast<DeclRefExpr>(e)) {
                auto *v = dyn_cast<VarDecl>(r->getDecl());
                // Clang's implicit read of an if condition variable points
                // to its name, before the initializer in source order.
                if (v && v->hasLocalStorage() && v->hasInit() && !mutated.contains(v) &&
                    (v->getType()->isBooleanType() || !slot.empty()) &&
                    (v->getLocation() == r->getLocation() || v->getInit()->getEndLoc() < r->getBeginLoc())) {
                    e = strip(v->getInit());
                    continue;
                }
            }
            if (blockedQueries.contains(e)) return truth == blocked;
            if (auto it = effects.find(e); it != effects.end() && it->second.handshake) {
                std::erase_if(flow.pending, [&](const auto &entry) {
                    if (entry.second != e || it->second.fields.at(entry.first) != slot) return false;
                    if (truth) flow.defined.insert(entry.first);
                    return true;
                });
            }
            bool constant;
            if (e->EvaluateAsBooleanCondition(constant, ast)) return constant == truth;
            break;
        }
        return true;
    };

    while (!queue.empty()) {
        auto *block = queue.front();
        queue.pop_front();
        auto flow = incoming.at(block);
        bool stopped = false;
        const Stmt *exit = function->getBody();
        for (const auto &element : *block) {
            auto step = element.getAs<CFGStmt>();
            if (!step) continue;
            const auto *site = step->getStmt();
            if (isa<ReturnStmt>(site)) exit = site;
            auto it = effects.find(site);
            if (it == effects.end()) continue;
            const auto &effect = it->second;
            if (effect.stop) {
                stopped = true;
                break;
            }
            for (const auto &port : effect.ports) {
                if (!closure && (blocked || blockedQueries.empty())) blockedRequests.insert(port);
                if (!flow.occupied.insert(port).second)
                    fail("E_SP_PORT", site, "multiple calls in one cycle can reach", port);
                if (closure) consumed.insert(port);
            }
            for (const auto &[leaf, slot] : effect.fields) {
                if (effect.handshake) {
                    flow.defined.erase(leaf);
                    flow.pending[leaf] = site;
                } else {
                    flow.defined.insert(leaf);
                    flow.pending.erase(leaf);
                }
            }
        }
        if (stopped) continue;
        const auto *test = block->getLastCondition();
        unsigned branch = 0;
        for (auto link : block->succs()) {
            bool truth = branch++ == 0;
            auto *next = link.getReachableBlock();
            if (!next) continue;
            Flow edge = flow;
            if (test && block->succ_size() == 2 && !isa<SwitchStmt>(block->getTerminatorStmt()) &&
                !feasible(edge, test, truth)) continue;
            // A simple comparison has no effects. Skip the header only on
            // the initial edge or on the proven exit after a single trip.
            auto loop = loopTests.find(next->getTerminatorStmt());
            if (loop != loopTests.end() && next->succ_size() == 2) {
                bool back = block->getLoopTarget() == loop->first;
                if (!back || !loop->second.second) {
                    bool enter = !back && loop->second.first;
                    next = (next->succ_begin() + !enter)->getReachableBlock();
                    if (!next) continue;
                }
            }
            if (next == &cfg->getExit()) {
                if (!blocked && !closure)
                    for (const auto &leaf : scope.leaves)
                        if (!edge.defined.contains(leaf))
                            fail("E_SP_DEF", exit, isa<ReturnStmt>(exit) ?
                                 "return can advance without defining" : "fallthrough can advance without defining", leaf);
                continue;
            }
            auto [entry, first] = incoming.try_emplace(next, edge);
            if (first || entry->second.merge(edge)) queue.push_back(next);
        }
    }
    return consumed;
}
} // namespace

std::set<ServiceEndpoint> analyzeStagedPipeline(const StagedContext &ctx, VulStagedPipeline &pipe) {
    vector<Scope> scopes;
    for (size_t i = 0; i < pipe.stages.size(); ++i) scopes.emplace_back(ctx, pipe, i);
    Diagnostics diag;
    vector<Reset> resets;
    auto unit = parseStages(ctx, scopes, resets, diag);
    if (!diag.error.empty()) {
        for (const auto &reset : resets)
            if (diag.line >= reset.firstLine && diag.line - reset.firstLine < reset.field.reset_codelines.size())
                reset.fail(diag.line, diag.column, diag.error);
        const auto *scope = &scopes.front();
        for (const auto &candidate : scopes)
            if (candidate.firstLine <= diag.line) scope = &candidate;
        const string code = diag.id == clang::diag::err_undeclared_var_use ? "E_SP_ESCAPE" : "E_SP_SCOPE";
        scope->fail(code, diag.line, diag.column, diag.error);
    }
    if (!unit) throw VulException("E_SP_SCOPE: cannot bind stages in " + pipe.name);
    auto &ast = unit->getASTContext();
    std::set<ServiceEndpoint> used;
    vector<StageAnalysis> passes;
    size_t nextReset = 0;
    for (const auto *d : ast.getTranslationUnitDecl()->decls()) {
        auto *ns = dyn_cast<NamespaceDecl>(d);
        if (!ns || ns->getName() != "__vul_bind") continue;
        for (const auto *decl : ns->decls()) {
            auto *fn = dyn_cast<FunctionDecl>(decl);
            if (fn && fn->getNameAsString() == "__vul_reset_" + to_string(nextReset)) {
                const auto &reset = resets.at(nextReset++);
                const auto &sm = ast.getSourceManager();
                if (auto *bad = LocalComputation{sm}.unsafe(fn->getBody())) {
                    auto pos = bad->getBeginLoc();
                    reset.fail(sm.getExpansionLineNumber(pos), sm.getExpansionColumnNumber(pos),
                               "expected a static initializer without external side effects");
                }
                continue;
            }
            if (!fn || fn->getNameAsString() != "__vul_stage_" + to_string(passes.size())) continue;
            auto &pass = passes.emplace_back(StageAnalysis{ctx, scopes.at(passes.size()), ast, *fn, used});
            pass.visit(fn->getBody(), true);
            pass.checkOrder(fn->getBody());
        }
    }
    if (passes.size() != scopes.size() || nextReset != resets.size())
        throw VulException("E_SP_SCOPE: incomplete stage binding in " + pipe.name);
    for (size_t i = 0; i < passes.size(); ++i) {
        auto &pass = passes[i];
        pass.checkFlow(false);
        if (!pass.blockedQueries.empty()) pass.checkFlow(true);
        pipe.stages[i].blocked_requests = std::move(pass.blockedRequests);
        // Combine adjacent edits, e.g. two scoped if statements without
        // whitespace or a folded condition following an initializer.
        for (auto &edit : pass.edits) {
            if (auto prefix = pass.insertions.extract(edit.start))
                edit.text = prefix.mapped() + edit.text;
        }
        for (const auto &[pos, text] : pass.insertions) pass.edits.push_back({pos, pos, text});
        if (!pass.edits.empty()) {
            using namespace apiinline;
            auto &lines = pipe.stages[i].codelines;
            lines = splitLinesKeepEnds(applyReplacements(joinLines(lines), std::move(pass.edits)));
        }
    }
    return used;
}
} // namespace vulmodule::detail
