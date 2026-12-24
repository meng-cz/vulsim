#include "vulcpp/reader.hpp"
#include "vulir/project.hpp"
#include "module/instance.hpp"

#include <algorithm>
#include <stdexcept>

namespace {
using namespace vulir;
namespace fs = std::filesystem;
const auto root = fs::path(__FILE__).parent_path().parent_path();

void check(bool ok, const string &message) {
    if (!ok) throw std::runtime_error("VULIR pipeline check failed: " + message);
}

Design example(const string &directory, const string &top, const string &child = {}) {
    const auto path = root / "example" / directory;
    Design design;
    vulcpp::readUnit(design, {}, path / "header.uh", FileRole::Header);
    vulcpp::readUnit(design, top, path / (top + ".vul"), FileRole::Module);
    if (!child.empty()) vulcpp::readUnit(design, child, path / (child + ".vul"), FileRole::Module);
    const auto &main = vulcpp::readUnit(design, {}, path / "Main.utb", FileRole::Harness);
    design.document.entry = Entry{top, main.id};
    design.document.origins.clear();
    design.environment = {};
    return design;
}

Node &pipeline(Design &design, const string &kind) {
    auto &decls = design.document.units.at(1).decls;
    auto it = std::ranges::find(decls, kind, &Node::kind);
    check(it != decls.end(), "missing " + kind);
    return *it;
}

void reject(const Design &design, const string &error) {
    try {
        elaborate(design);
    } catch (const VulException &e) {
        if (string(e.what()).find(error) != string::npos) return;
        throw;
    }
    throw std::runtime_error("Expected VULIR pipeline rejection " + error);
}

void fixedPipeline() {
    auto design = example("pipeline_requests", "Checkout");
    auto &pipe = pipeline(design, "pipeline");
    check(pipe.attrs.at("latency") == "TOTAL_LATENCY" && !pipe.attrs.contains("decomp"),
          "symbolic latency and implicit decomp");
    vector<string> kinds;
    for (const auto &e : pipe.endpoints) kinds.push_back(e.kind);
    check(kinds == vector<string>{"ireg", "ireg", "ivalid", "request_at", "request_at", "oreg", "ovalid"} &&
          pipe.endpoints[3].attrs.at("stage") == "PRICE_STAGE" && pipe.endpoints[4].attrs.at("stage") == "POST_STAGE",
          "fixed endpoint order and stage expressions");

    const auto project = elaborate(design);
    const auto &top = *project.top_module_instance;
    const auto &checkout = top.pipelines.at(0);
    check(top.requests.size() == 2 && checkout.requests.at("price") == 2 && checkout.requests.at("post") == 4 &&
          checkout.latency == 5 && !checkout.decomp && top.maxRequestPipelineLatency() == 5,
          "request references, stage numbers and writeback");
    check(checkout.endpoints == vector<string>{"item", "count", "issue", "ticket", "complete"} &&
          checkout.calls.at(0).name == "price" && checkout.calls.at(1).name == "post", "registers and calls");
    const auto &callbacks = project.test_harness.callback_order;
    check(callbacks.at(0).endpoint.first == "price" && callbacks.at(1).endpoint.first == "post" &&
          callbacks[0].on_execute && callbacks[1].on_execute, "deferred callback order");

    // Edit the same document, without supplying replacement source text.
    pipe.endpoints[4].attrs["stage"] = "PRICE_STAGE + 1";
    const auto edited = elaborate(design);
    check(edited.top_module_instance->pipelines.at(0).requests.at("post") == 3 &&
          checkout.requests.at("post") == 4, "independent specializations");
    pipe.endpoints[4].attrs["stage"] = "TOTAL_LATENCY + 1";
    reject(design, "PIPELINE REQUEST stage exceeds latency");
}

Node when(const string &id, const string &expr, vector<Node> children) {
    Node result{"when", id, {{"expr", expr}}};
    result.decls = std::move(children);
    return result;
}

void stagedPipeline() {
    auto design = example("staged_pipeline", "Top", "Producer");
    auto &pipe = pipeline(design, "staged_pipeline");
    auto &decls = pipe.decls;
    const auto &compute = decls.at(0);
    check(compute.kind == "stage" && compute.states.at(0).reset.value().text.find("age = 1U") != string::npos &&
          compute.body.value().text.find("STATE(") == string::npos &&
          compute.body->text.find("age.setnext") != string::npos, "STATE separated from behavior");

    const auto project = elaborate(design);
    const auto &top = *project.top_module_instance;
    const auto &scale = top.staged_pipelines.at(0);
    check(scale.iregs.at(0).name == "x" && scale.oregs.at(0).name == "y" && scale.ovalid == "done",
          "staged endpoints");
    check(scale.stages.at(0).states.at(0).name == "age" && scale.stages[0].outputs.at(0).name == "product" &&
          scale.stages.at(1).name == "writeback" && top.child_driven_ports.contains("submit"),
          "stages, boundary and child handshake");
    const auto age = std::ranges::find(top.registers, "scale.compute.state.age", &VulStaticRegister::trace_path);
    check(age != top.registers.end() && !age->reset_codelines.empty(), "lowered private state reset");

    // The writer of product changes from compute to adjust. Neither input
    // contains any coordinates, and both use the same trailing boundary.
    Node prepare{"stage", "prepare", {{"name", "prepare"}}};
    prepare.body = Code{"raw = x;"};
    Node raw{"pipevar", "raw", {{"name", "raw"}, {"type", "uint32_t"}}};
    Node adjust{"stage", "adjust", {{"name", "adjust"}}};
    adjust.body = Code{"product = raw * 10U;"};
    decls = {when("short", "!EXTRA", {compute}),
             when("long", "EXTRA", {prepare, when("nested", "EXTRA", {raw, adjust})}),
             decls.at(1), decls.at(2)};
    design.document.units[1].decls.push_back({"bool_parameter", "extra", {{"name", "EXTRA"}, {"default", "false"}}});
    const auto shortened = elaborate(design);
    const auto &shortStages = shortened.top_module_instance->staged_pipelines.at(0).stages;
    check(shortStages.size() == 2 && shortStages[0].name == "compute" &&
          shortStages[0].outputs.at(0).name == "product", "disabled intermediate stage");
    design.document.units.back().actuals.push_back({"EXTRA", "bool", "true"});
    const auto extended = elaborate(design);
    const auto &longStages = extended.top_module_instance->staged_pipelines.at(0).stages;
    check(longStages.size() == 3 && longStages[0].name == "prepare" && longStages[0].outputs.at(0).name == "raw" &&
          longStages[1].name == "adjust" && longStages[1].outputs.at(0).name == "product" &&
          longStages[2].name == "writeback", "nested WHEN and effective boundaries");

    auto &tail = pipeline(design, "staged_pipeline").decls.back();
    const auto writeback = tail;
    tail.body = Code{"y = raw;"};
    reject(design, "E_SP_SCOPE");
    tail.body = Code{"y = product; STATE(late, bool);"};
    reject(design, "E_SP_POS");
    tail = when("tail", "!EXTRA", {writeback});
    reject(design, "PIPEVAR product after final stage adjust");
}

// Open hardware pins can wait for a combinational answer. A testbench
// request returning before sim_execute() cannot depend on a stage callback.
void immediatePush() {
    Node ack{"request", "ack", {{"name", "ack"}}};
    ack.handshake = true;
    Node pipe{"staged_pipeline", "p", {{"name", "p"}}};
    pipe.endpoints.push_back({"ireg", "x", {{"name", "x"}, {"type", "uint32_t"}}});
    Node stage{"stage", "s", {{"name", "s"}}};
    stage.body = Code{"if (!ack()) s.stall();"};
    pipe.decls.push_back(stage);
    Node issue{"service", "issue", {{"name", "issue"}, {"ready", "p.can_push()"}}};
    issue.body = Code{"p.pushnext(1U);"};
    Node send{"request", "send", {{"name", "issue"}}};
    send.handshake = true;
    Node reply{"service", "reply", {{"name", "ack"}, {"ready", "true"}}};
    reply.body = Code{};
    Node run{"simulation", "run"};
    run.body = Code{"issue(); sim_nextcycle();"};
    Design design;
    design.document.units = {{"module", "top", "Top", {ack, pipe, issue}},
                             {"harness", "main", {}, {send, reply, run}}};
    design.document.entry = Entry{"Top", "main"};
    reject(design, "cannot return before sim_execute()");
    design.document.entry->harness.reset();
    const auto hardware = elaborate(design, {}, VulComponentBackend::RTL);
    check(!hardware.sim_top && !hardware.top_module_instance->action_order.empty(), "open pin schedule");
}
} // namespace

void testVulirPipelines() {
    fixedPipeline();
    stagedPipeline();
    immediatePush();
}
