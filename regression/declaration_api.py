#!/usr/bin/env python3
"""Canonical declaration grammar and editor-only C++ declarations."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SOURCE = r'''
#include "vulcpp/declaration_args.hpp"
#include "vulcpp/common.hpp"
#include "vulcpp/pipeline_reader.hpp"
#include <stdexcept>

void check(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}
cppparse::MacroEntry parse(const std::string &source) {
    return normalizeDeclaration(cppparse::findAllMacroEntries({source}).at(0));
}
void equivalent(const std::string &left, const std::string &right) {
    check(parse(left).args == parse(right).args, "positional/named declarations differ");
}
void rejected(const std::string &source, const std::string &message) {
    try { parse(source); }
    catch (const VulException &e) {
        check(std::string(e.what()).find(message) != std::string::npos, e.what());
        check(std::string(e.what()).find("line 1") != std::string::npos, "missing source position");
        return;
    }
    throw std::runtime_error("expected rejection: " + source);
}
int main() {
    equivalent("CONFIG(width, (4 < 5 ? 8 : 16));", "CONFIG(value=(4 < 5 ? 8 : 16), name=width);");
    equivalent("CONFIG(width, 2<3);", "CONFIG(name=width, value=2<3);");
    equivalent("PARAMETER(N, 2);", "PARAMETER(value=2, name=N);");
    equivalent("TYPE_PARAMETER(T, Int<37>);", "TYPE_PARAMETER(type=Int<37>, name=T);");
    equivalent("BOOL_PARAMETER(S, false);", "BOOL_PARAMETER(value=false, name=S);");
    equivalent("DERIVED(M, bitwidth(T));", "DERIVED(value=bitwidth(T), name=M);");
    equivalent("EXPORT_VALUE(Size, N);", "EXPORT_VALUE(value=N, name=Size);");
    equivalent("EXPORT_TYPE(Word, T);", "EXPORT_TYPE(type=T, name=Word);");
    equivalent("MODULE_ALIAS(B, A, TYPE(T)=Int<5>);", "MODULE_ALIAS(module=A, name=B, TYPE(T)=Int<5>);");
    rejected("CHILD_INSTANCE(M, n, TYPE(W)=int, PARAM(W)=2);", "E_ARG");
    rejected("OPTION_PARAMETER(MODE, MISSING, NORMAL);", "E_ARG");
    rejected("MODULE_PARAMETER(M);", "E_ARG");
    equivalent("STRUCT(Tag) { bool flag; };", "STRUCT(name=Tag) { bool flag; };");
    equivalent("ENUM(State) { Idle, Busy };", "ENUM(name=State) { Idle, Busy };");
    equivalent("WIRE(w, Word) {}", "WIRE(type=Word, name=w) {}");
    equivalent("QUERY(status, Word);", "QUERY(type=Word, name=status);");
    equivalent("QUERY(status, Word, true);", "QUERY(debug=true, type=Word, name=status);");
    equivalent("PIPELINE(p, 2, IREG(x, Word), OREG(y, Word)) { y=x; }",
               "PIPELINE(latency=2, name=p, IREG(x, Word), OREG(y, Word)) { y=x; }");
    equivalent("PIPELINE(p, 2, 1, IREG(x, Word), OREG(y, Word)) { y=x; }",
               "PIPELINE(decomp=1, name=p, latency=2, IREG(x, Word), OREG(y, Word)) { y=x; }");
    const auto inferred = parse("PIPELINE(p, REQUEST(r, 3)) { r(); }");
    const auto explicit_zero = parse("PIPELINE(p, decomp=0, REQUEST(r, 3)) { r(); }");
    check(inferred.args[1].empty() && inferred.args[2].empty(), "preserve omitted latency and decomp");
    check(explicit_zero.args[1].empty() && explicit_zero.args[2] == "0", "preserve explicit decomp");
    auto endpoints = vulcpp::readEndpoints(parse(
        "PIPELINE(p, N+1, IREG(name=x, type=T) { x=1; }, REQUEST(r, stage=N), OREG(y, T)) {}"));
    check(endpoints.size() == 3 && endpoints[0].name == "IREG" && endpoints[0].has_body &&
          endpoints[1].name == "PIPELINE_REQUEST" && endpoints[1].args.at(1) == "N" &&
          endpoints[2].name == "OREG", "ordered symbolic endpoints");
    auto stage = cppparse::findAllMacroEntries({
        "STAGE(s) { STATE(a, T); STATE(type=TYPEOF(child, Word), name=b) {",
        "  if (flag) { b = 1; }",
        "} a.setnext(b.get()); auto label = \"STATE()\"; }"
    }).at(0);
    const auto before = stage.body;
    const auto states = vulcpp::readStates(stage);
    check(states.size() == 2 && !states[0].has_body && states[1].has_body &&
          states[1].args.at(1) == "TYPEOF(child, Word)" && states[1].body.at(0) == before.at(1) &&
          states[1].pos.column > states[0].pos.column, "state prefix and reset");
    check(stage.body.at(0).find_first_not_of(' ') == std::string::npos &&
          stage.body.at(1).find_first_not_of(' ') == std::string::npos &&
          stage.body.at(2) == " " + before.at(2).substr(1), "stage body coordinates and literals");
    check(vulcpp::readStates(stage).empty(), "prefix extracted only once");
    for (const auto &invalid : {"STAGED_PIPELINE(p, IVALID(iv)) {}",
                                "STAGED_PIPELINE(p, IREG(x, T, ports=1)) {}",
                                "PIPELINE(p, 2, IREG(x, T), OREG(y, T) {}) {}"}) {
        try { vulcpp::readEndpoints(parse(invalid)); }
        catch (const VulException &) { continue; }
        throw std::runtime_error("invalid endpoint accepted");
    }
    rejected("PIPELINE(p, 2, decomp=0, decomp=1, REQUEST(r, 1)) {}", "more than once");
    rejected("PIPELINE(p, decomp=1, IREG(x, Word), OREG(y, Word)) {}", "requires parameter 'latency'");
    equivalent("STAGED_PIPELINE(p, IREG(x, Word), OVALID(v)) {}",
               "STAGED_PIPELINE(name=p, IREG(x, Word), OVALID(v)) {}");
    equivalent("STAGE(s) {}", "STAGE(name=s) {}");
    equivalent("PIPEVAR(q, Word);", "PIPEVAR(type=Word, name=q);");
    equivalent("STATE(age, Word);", "STATE(type=Word, name=age);");
    rejected("STAGED_PIPELINE() {}", "requires parameter 'name'");
    rejected("STAGE(s, stage=1) {}", "unknown attribute 'stage'");
    rejected("PIPEVAR(q, Word, dims=[1]);", "unknown attribute 'dims'");
    rejected("STATE(age, Word, ports=2);", "unknown attribute 'ports'");
    equivalent("IREG(x, Word, 2);", "IREG(type=Word, ports=2, name=x);");
    equivalent("OREG(y, Word);", "OREG(type=Word, name=y);");
    equivalent("IVALID(v, 2);", "IVALID(ports=2, name=v);");
    equivalent("OVALID(v);", "OVALID(name=v);");
    equivalent("ALIAS(M, uint32_t, [2,clog2(9)]);", "ALIAS(type=uint32_t, dims=[2,clog2(9)], name=M);");
    equivalent("REGISTER(r, uint32_t, 2, [4]);", "REGISTER(name=r, dims=[4], type=uint32_t, ports=2);");
    equivalent("REQUEST(send, true, [2,3], ARG(uint32_t) x, RESP(bool) y);",
               "REQUEST(name=send, dims=[2,3], handshake=true, ARG(uint32_t) x, RESP(bool) y);");
    equivalent("SERVICE(s, true, [], -1, (1 < 2 && 3 >= 2), ARG(uint32_t) x) {}",
               "SERVICE(name=s, priority=-1, ready=(1 < 2 && 3 >= 2), dims=[], handshake=true, ARG(uint32_t) x) {}");
    equivalent("ROM(r, 32, 8, 2, \"a=b.hex\");", "ROM(init=\"a=b.hex\", size=8, name=r, read_ports=2, data_width=32);");
    equivalent("SET(t, Tag, 2, 3, mru, KeyHash(uint8_t, key.id), 2, 1);",
               "SET(key=Tag, name=t, sets=3, ways=2, policy=mru, read_ports=2, write_ports=1, hash=KeyHash(uint8_t, key.id));");
    equivalent("MAP(t, Word, Word, ways=2, sets=3, KeyHash(uint32_t, key >> 1));",
               "MAP(name=t, value=Word, key=Word, sets=3, ways=2, hash=KeyHash(uint32_t, key >> 1));");
    equivalent("SYNCMAP(t, Word, Word, 2, 3, lru, KeyHash(uint32_t, key), write_first, 1, 2);",
               "SYNCMAP(t, Word, Word, ways=2, sets=3, policy=lru, hash=KeyHash(uint32_t, key), "
               "mode=write_first, read_ports=1, write_ports=2);");
    equivalent("SYNCSET(t, Word, read_ports=3, write_ports=2);",
               "SYNCSET(write_ports=2, name=t, read_ports=3, key=Word);");
    equivalent("PRIORITYQUEUE(q, Word, 5, 2, 3, 4, min_first, write_first);",
               "PRIORITYQUEUE(key=Word, name=q, read_ports=2, write_ports=3, depth=5, "
               "mode=write_first, order=min_first, priority_bits=4);");
    equivalent("PRIORITYMAP(q, Tag, Word, 3, KeyHash(Int<9>, key.id), order=min_first);",
               "PRIORITYMAP(key=Tag, value=Word, depth=3, name=q, order=min_first, hash=KeyHash(Int<9>, key.id));");
    equivalent("IDPOOL(t, 7, 2, 3, round_robin, alloc_first);",
               "IDPOOL(mode=alloc_first, size=7, name=t, policy=round_robin, free_ports=3, alloc_ports=2);");
    equivalent("LINKEDLIST(l, Word, 5, 2, 1, write_first, head_mode=read_first);",
               "LINKEDLIST(name=l, head_mode=read_first, depth=5, type=Word, read_ports=2, mode=write_first, write_ports=1);");
    equivalent("QUEUE(q, uint8_t, 8, 2, 3);", "QUEUE(type=uint8_t, name=q, deq_width=3, depth=8, enq_width=2);");
    equivalent("BRAM(r, uint32_t, 8, 1, 1, 1rw);", "BRAM(name=r, type=uint32_t, size=8, mode=1rw, read_ports=1, write_ports=1);");
    equivalent("CHILD_INSTANCE(Node, n, [2], PARAM(W)=8, PARAM(ROW)=COORD(0));",
               "CHILD_INSTANCE(name=n, module=Node, dims=[2], PARAM(W)=8, PARAM(ROW)=COORD(0));");
    equivalent("CHILD_INSTANCE(Node, n, PARAM( ROW )=COORD(0));",
               "CHILD_INSTANCE(Node, n, PARAM(ROW)=COORD(0));");
    check(parseCoordinateBindingValue(" COORD ( 1 + clog2(2) ) ") == std::optional<std::string>{"1 + clog2(2)"}, "coordinate dimension expression");
    check(!parseCoordinateBindingValue("WIDTH+1") && !parseCoordinateBindingValue("COORD_WIDTH"), "constant parameter must remain an expression");
    equivalent("CONNECT_CR_CS(a, out, b, in);", "CONNECT_CR_CS(dstserv=in, dstchild=b, srcchild=a, srcreq=out);");
    equivalent("CONNECT_CR_S(a, out, in);", "CONNECT_CR_S(dstserv=in, srcchild=a, srcreq=out);");
    equivalent("CONNECT_CR_R(a, out, exposed);", "CONNECT_CR_R(dstreq=exposed, srcchild=a, srcreq=out);");
    equivalent("CONNECT_S_CS(in, b, in);", "CONNECT_S_CS(dstserv=in, srcserv=in, dstchild=b);");
    equivalent("USE_CHILD_SERVICE(n[*], in, alias, [2], ARG(uint32_t) x);",
               "USE_CHILD_SERVICE(service=in, instance=n[*], dims=[2], alias=alias, ARG(uint32_t) x);");
    equivalent("USE_CHILD_QUERY(n[*], status, alias, uint32_t, [2]);",
               "USE_CHILD_QUERY(query=status, instance=n[*], type=uint32_t, dims=[2], alias=alias);");
    equivalent("VERSION(v) {}", "VERSION(name=v) {}");
    equivalent("USE_VERSION(v);", "USE_VERSION(name=v);");
    equivalent("TOP(\"a=b.vul\");", "TOP(path=\"a=b.vul\");");
    equivalent("PROJECT(\".\");", "PROJECT(path=\".\");");
    check(parse("REQUEST(r, ARG(uint32_t) x);").args.size() == 2, "default handshake must stay implicit");
    check(parse("SERVICE(s, ready=true) {}").args == std::vector<std::string>{"s", "ready=true"}, "ready must retain implicit handshake");
    equivalent("ALIAS(A, uint32_t, [1'024, 2]);", "ALIAS(name=A, type=uint32_t, dims=[1'024, 2]);");
    check(parse("ALIAS(pair, std::array<Int<8>, 2>);").args.size() == 2, "template type split");
    check(parse("ALIAS(pair, std::array<Int<(4>2 ? clog2(8) : 1)>, 2>);").args.size() == 2, "nested template comparison split");
    check(parse("SERVICE(s, ready=1<2, priority=3) {}").args.size() == 3, "unparenthesized comparison split");
    check(!parseKeyValueArg("x == y") && !parseKeyValueArg("x <= y") &&
          !parseKeyValueArg("f(x = 1)") && !parseKeyValueArg("\"a=b\""), "assignment tokenizer");
    check(parseKeyValueArg("value=1'024 + 2")->second == "1'024 + 2", "digit separator");
    for (const auto &source : {"REGISTER_MUL(r, uint32_t, 2);", "REGISTER_ARRAY1(r, uint32_t, 4, 1);",
         "ALIAS_ARRAY1(A, uint32_t, 4);", "ALIAS_ARRAY2(A, uint32_t, 4, 2);",
         "REQUEST_READY(r);", "SERVICE_READY(s, true) {}", "SERVICE_PRIO(s, 2) {}",
         "SERVICE_PRIO_READY(s, 2, true) {}", "CHILD_INSTANCE_ARRAY1(N, n, 2);",
         "CHILD_INSTANCE_ARRAY2(N, n, 2, 3);", "BRAM_1RW(r, uint32_t, 8);",
         "QUEUE_MP(q, uint32_t, 8, 2, 2);", "USE_CHILD_SERVICE_PORT(n, s, a);"}) rejected(source, "has been removed; use");
    rejected("REGISTER(r, type=uint32_t, 2);", "positional attributes cannot follow");
    rejected("REGISTER(r, uint32_t, ports=1, ports=2);", "specified more than once");
    rejected("REGISTER(r, uint32_t, name=r);", "specified more than once");
    rejected("REGISTER(r, uint32_t, portnum=2);", "use ports");
    rejected("REQUEST(r, array=2);", "use dims");
    rejected("REQUEST(r, ARRAY(2));", "ARRAY(...) has been removed");
    rejected("REGISTER(r, uint32_t, dim=2);", "use dims");
    rejected("ALIAS(A, uint32_t, 4);", "bracketed dimension list");
    rejected("ALIAS(A, uint32_t, dims=[2,,3]);", "empty dimension expression");
    rejected("REGISTER(r, uint32_t, dims=[2,]);", "empty dimension expression");
    rejected("REGISTER(r, uint32_t, dims=);", "cannot be empty");
    rejected("REGISTER(r, uint32_t, 1, [2], 3);", "too many positional");
    rejected("REGISTER(name=r);", "requires parameter 'type'");
    rejected("ROM(r, 32, 8);", "requires parameter 'init'");
    rejected("CHILD_INSTANCE(N, n, WIDTH=32);", "PARAM(name)=value");
    rejected("CHILD_INSTANCE(N, n, PARAM(W)=2, PARAM(W)=3);", "specified more than once");
    rejected("CHILD_INSTANCE(N, n, COORD(0)=ROW);", "use PARAM(name)=COORD(dim)");
    rejected("CHILD_INSTANCE(N, n, PARAM(ROW)=COORD(0), PARAM(ROW)=3);", "specified more than once");
    rejected("CHILD_INSTANCE(N, n, PARAM(ROW)=3, PARAM(ROW)=COORD(0));", "specified more than once");
    rejected("CHILD_INSTANCE(N, n, PARAM( ROW )=COORD(0), PARAM(ROW)=3);", "specified more than once");
    rejected("CHILD_INSTANCE(N, n, PARAM(ROW)=COORD());", "dimension cannot be empty");
    rejected("CHILD_INSTANCE(N, n, PARAM(ROW)=COORD(0)+1);", "without trailing expressions");
    rejected("CHILD_INSTANCE(N, n, PARAM(ROW)=COORD(0,1));", "exactly one dimension expression");
    rejected("SERVICE(s, ARG(uint32_t) x, ready=true) {}", "attributes must precede");
    for (const auto &macro : {"HELPER", "INTERFACE", "TICK_IMPL", "GLOBAL", "SIMULATION"}) {
        check(parse(std::string(macro) + "() {}").args.empty(), "unexpected arguments");
        rejected(std::string(macro) + "(1) {}", "too many positional");
    }
    rejected("QUERY(result, Word, dims=[1]);", "unknown attribute");
    rejected("PIPELINE(p, IREG(x, Word), OREG(y, Word)) {}", "requires parameter 'latency'");
    rejected("OREG(y, Word, ports=1);", "unknown attribute");
    rejected("IVALID(v, dims=[]);", "unknown attribute");
    rejected("PRIORITYMAP(q, Word, Word, 3, KeyHash(int, key), KeyHash(int, key));", "duplicate KeyHash");
    rejected("REGISTER(r,);", "empty argument");
}
'''

EDITOR_SOURCE = r'''
#include <defhelper.hpp>
#include <run.hpp>
#include <type_traits>
CONFIG(N, 8);
PARAMETER(W, 32);
TYPE_PARAMETER(Payload, Int<37>);
TYPE_PARAMETER(Required);
BOOL_PARAMETER(Enabled, true);
OPTION_PARAMETER(Mode, ShortPath, ShortPath, LongPath);
OPTION_PARAMETER(MainMode, SelectedInDut);
DERIVED(FastPath, Enabled && Mode == ShortPath);
static_assert(FastPath && std::is_same_v<Payload, Int<37>> && std::is_same_v<Required, uint32_t>);
static_assert(std::is_integral_v<decltype(MainMode)>);
STRUCT(Packet) { uint32_t data; bool valid; };
ENUM(State) { Idle, Busy };
ALIAS(Word, uint32_t);
REGISTER(count, Word);
REGISTER(packet, Packet, 2) { packet.valid = true; }
WIRE(enabled, bool) { enabled = false; }
STAGED_PIPELINE(scale, IREG(x, Word) { x = 1U; }, OREG(y, Word), OVALID(done)) {
    STAGE(single_stage) {
        STATE(age, Word) { age = 7U; }
        age.setnext(age.get() + 1U);
        if (single_stage.isstalled()) single_stage.stall();
        if (x == 0U) single_stage.flush();
        y = x + age.get();
    }
}
static_assert(std::is_same_v<decltype(scale.can_push()), bool>);
static_assert(std::is_same_v<decltype(scale.pushnext(Word{})), void>);
static_assert(std::is_same_v<decltype(y), Word> && std::is_same_v<decltype(done), bool>);
REQUEST(send, ARG(Word) value);
REQUEST(fetch, true, ARG(uint32_t) address, RESP(Word) value);
REQUEST(ping);
REQUEST(plain, false, RESP(Word) value);
SERVICE(receive, ARG(Word) value) { count.setnext(value); }
QUERY(status, Word) { return count.get(); }
QUERY(snapshot, Word, debug=true) { return count.get(); }
CHILD_INSTANCE(Node, node);
USE_CHILD_SERVICE(node, receive, child_receive, ARG(Word) value);
USE_CHILD_QUERY(node, status, child_status, Word);
CONNECT_CR_CS(a, out, b, in);
CONNECT_CR_S(a, out, in);
CONNECT_CR_R(a, out, exposed);
CONNECT_S_CS(in, b, in);
SET(keys, Word, ways=2);
MAP(table, Word, Word, sets=3, KeyHash(uint32_t, key >> 1));
SYNCSET(pending, Word, mode=write_first);
SYNCMAP(cache, Word, Word, policy=lru, read_ports=3, write_ports=2);
static_assert(std::is_same_v<decltype(cache.readnext<2>(0)), void>);
static_assert(std::is_same_v<decltype(cache.hit<2>()), bool>);
static_assert(std::is_same_v<decltype(cache.value<2>()), Word>);
static_assert(std::is_same_v<decltype(cache.writenext<1>(0, 0)), void>);
PRIORITYQUEUE(ready, Word, N, priority_bits=4, read_ports=2);
static_assert(std::is_same_v<decltype(ready.pushnext(1)), void>);
static_assert(std::is_same_v<decltype(ready.key<1>()), Word>);
PRIORITYMAP(tasks, uint8_t, Word, N, KeyHash(uint8_t, key));
static_assert(std::is_same_v<decltype(tasks.pushnext(1, 2)), void>);
static_assert(std::is_same_v<decltype(tasks.key()), uint8_t>);
static_assert(std::is_same_v<decltype(tasks.value()), Word>);
IDPOOL(tags, N, alloc_ports=2);
static_assert(std::is_same_v<decltype(tags.id<1>()), uint32_t>);
static_assert(std::is_same_v<decltype(tags.freed()), bool>);
LINKEDLIST(work, Word, N, head_read_ports=2, tail_write_ports=3);
static_assert(std::is_same_v<decltype(work.pop_head_next<1>()), void>);
static_assert(std::is_same_v<decltype(work.head_value<1>()), Word>);
static_assert(std::is_same_v<decltype(work.push_tail_next<2>(0)), void>);
static_assert(std::is_same_v<decltype(work.tail_accepted<2>()), bool>);
QUEUE(q, Word, N);
QUEUE(mp, Word, N, 2, 3);
BRAM(ram, Word, N);
BRAM(mpram, Word, N, 2, 2);
BRAM(single, Word, N, 1, 1, 1rw);
ROM(rom, W, N, 1, "values.hex");
static_assert(std::is_same_v<decltype(count), VulRegister<Word>>);
static_assert(std::is_same_v<decltype(packet), VulRegister<Packet, 2>>);
static_assert(std::is_same_v<decltype(send(Word{})), void>);
static_assert(std::is_same_v<decltype(fetch(0, std::declval<Word&>())), bool>);
static_assert(std::is_same_v<decltype(plain(std::declval<Word&>())), void>);
static_assert(std::is_same_v<decltype(ping()), void>);
static_assert(std::is_same_v<decltype(&child_status), Word(*)()>);
static_assert(std::is_same_v<decltype(q), VulQueue<Word, N>>);
static_assert(std::is_same_v<decltype(mp), VulQueueMP<Word, N, 2, 3>>);
static_assert(std::is_same_v<decltype(single), VulBRAM1RW<Word, N>>);
TICK_IMPL() { count.setnext(count.get() + 1); q.enqnext(count.get()); }
TOP("Top.vul"); PROJECT(".");
GLOBAL() { int cycles = 0; }
SIMULATION() { ++cycles; sim_nextcycle(); sim_reset(); sim_exit(); }
'''

with tempfile.TemporaryDirectory(prefix="vul-declarations-") as directory:
    path = Path(directory)
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    source = path / "declarations.cpp"
    source.write_text(SOURCE)
    sources = ["vulcpp/declaration_args.cpp", "vulcpp/pipeline_reader.cpp", "vulcpp/common.cpp", "vulir/arguments.cpp", "errormsg.cpp", "type.cpp",
               "cppparse/source.cpp", "cppparse/scanning.cpp", "cppparse/macro_entries.cpp"]
    executable = path / "declarations"
    subprocess.run(compiler + ["-std=c++20", "-I", str(ROOT / "src"), str(source)]
                   + [str(ROOT / "src" / name) for name in sources]
                   + ["-o", str(executable)], check=True, cwd=ROOT)
    subprocess.run([str(executable)], check=True, cwd=ROOT)
    editor = path / "editor.utb"
    editor.write_text(EDITOR_SOURCE)
    subprocess.run(compiler + ["-std=c++20", "-x", "c++", "-fsyntax-only", "-I", str(ROOT / "vullib"), str(editor)],
                   check=True, cwd=ROOT)
print("declaration API check PASS: canonical grammar, diagnostics and editor types")
