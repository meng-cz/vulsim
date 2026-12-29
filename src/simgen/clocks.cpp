#include "detail.hpp"

namespace simgen::detail {
// Flatten only the clock boundaries and queues. All ordinary subtrees keep
// their original transaction schedule. Paths and grouping are compile-time.
void emitClockSchedule(const VulStaticModuleInstance &top, vector<string> &out,
                       const vector<string> &clear_guards, bool scheduled, bool tracing, bool journal) {
    const auto &plan = *top.clock_plan;
    using std::to_string;
    auto edge = [](uint32_t id) { return "__vul_edge" + std::to_string(id); };
    auto phase = [](uint32_t id) { return "__vul_phase" + std::to_string(id); };
    const bool multi = plan.sources.size() > 1;
    using Root = std::pair<const VulStaticModuleInstance *, string>;
    map<uint32_t,vector<Root>> domains;
    std::unordered_map<VulInstanceID, Root> paths;
    map<string,vector<string>> commits;
    auto walk = [&](auto &self, const VulStaticModuleInstance &m, const string &path, bool flat) -> void {
        if (&m == &top || m.clockBoundary()) {
            domains[m.clock_id].emplace_back(&m,path);
            flat = !m.action_order.empty();
        }
        if (flat) paths.emplace(m.instance_id, Root{&m,path});
        for (const auto &[name,c] : m.queue_clocks) {
            const auto w = edge(c.writer), r = edge(c.reader);
            const auto guard = c.writer == c.reader ? w : w + " || " + r;
            commits[guard].push_back(path + "__vul_async_q_" + name + ".commit(" +
                (c.cdc ? w + ", " + r : "") + ");\n");
        }
        if (m.children.empty()) return;
        const ChildLayout layout(m);
        for (const auto &group : layout.groups)
            for (size_t i = 0; i < group.nodes.size(); ++i)
                self(self,*group.nodes[i],path + group.field + (group.indexed() ? "[" + to_string(i) + "]." : "->"),flat);
    };
    walk(walk,top,"__instptr_top->",false);
    auto emit = [&](const string &line) { out.push_back(line + "\n"); };
    auto append = [&](const vector<string> &lines) { out.insert(out.end(),lines.begin(),lines.end()); };
    const string args = multi ? "uint64_t edges = ~0ULL" : "";
    if (multi) append(emission::testConstants(plan));
    // Sample all edges before entering any module. The same snapshot drives
    // both stages, queue strobes and the subsequent advance of the dividers.
    for (uint32_t i = 0; i < plan.clocks.size(); ++i) {
        const auto &c = plan.clocks[i];
        if (!multi && !i) emit("static constexpr bool " + edge(i) + " = true;");
        else emit("bool " + edge(i) + " = false;");
        if (c.divisor > 1) emit("uint32_t " + phase(i) + " = " + to_string(c.resetCounter()) + "u;");
    }
    emit("void sim_nextcycle(" + args + ") { sim_execute(" + (multi ? "edges" : "") + "); sim_commit(); }");
    emit("void sim_execute(" + args + ") {");
    if (journal && multi) emit("__vul_journal.field<64>(\"edges\", edges, true);");
    if (multi)
        for (const auto &[name,id] : plan.sources)
            emit(edge(id) + " = (edges & CLK_" + name + ") != 0;");
    for (uint32_t i = 0; i < plan.clocks.size(); ++i) {
        const auto &c = plan.clocks[i];
        if (c.divisor > 1)
            emit(edge(i) + " = " + edge(c.parent) + " && " + phase(i) +
                 " == " + to_string(c.divisor-1) + "u;");
    }
    for (const auto &[id,roots] : domains) {
        emit("if (" + edge(id) + ") {");
        for (const auto &[root,p] : roots) {
            if (root->action_order.empty()) emit(p + TickFunctionName + "();");
            for (const auto &action : root->action_order) {
                const auto &[instance,path] = paths.at(action.instance);
                const auto method = action.fixed_pipeline
                    ? "__vul_pipeline_" + instance->pipelines.at(action.index).name + "_execute"
                    : "__tick" + to_string(action.index);
                emit(path + method + "();");
            }
        }
        emit("}");
    }
    emit("}");
    emit("void sim_commit() {");
    for (const auto &[id,roots] : domains) {
        emit("if (" + edge(id) + ") {");
        if (!id) {
            append(clear_guards);
            if (scheduled) emit("__vul_pipeline_tasks.advance();");
        }
        for (const auto &[_,p] : roots) emit(p + ApplyTickFunctionName + "();");
        emit("}");
    }
    for (const auto &[guard,lines] : commits) {
        emit("if (" + guard + ") {");
        append(lines);
        emit("}");
    }
    for (uint32_t i = 0; i < plan.clocks.size(); ++i) {
        const auto &c = plan.clocks[i];
        if (c.divisor > 1)
            emit("if (" + edge(c.parent) + ") " + phase(i) + " = " + edge(i) + " ? 0 : " + phase(i) + " + 1;");
    }
    if (tracing) emit("trace_commit();");
    if (journal) emit("__vul_journal.commit();");
    emit("}");
    emit("void sim_reset() {");
    if (journal) emit("__vul_journal.event(\"reset\");");
    append(clear_guards);
    if (scheduled) emit("__vul_pipeline_tasks.reset();");
    for (uint32_t i = 0; i < plan.clocks.size(); ++i) {
        const auto &c = plan.clocks[i];
        if (multi || i) emit(edge(i) + " = false;");
        if (c.divisor > 1) emit(phase(i) + " = " + to_string(c.resetCounter()) + "u;");
    }
    if (tracing) emit("trace_discard_transactions();");
    emit("__instptr_top->reset();");
    if (tracing) emit("__instptr_top->__vul_trace_registers(true);");
    emit("}");
}
} // namespace simgen::detail
