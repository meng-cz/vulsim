// This executable deliberately links the RTL backend without vulcpp_frontend.
#include "emission/names.hpp"
#include "vulir/project.hpp"
#include "emission/groups.hpp"
#include "module/instance.hpp"
#include "rtlgen.h"

#include <fstream>
#include <iostream>
#include <stdexcept>

void testVulirValidation();
void testVulirSpecialize();

namespace {
using namespace vulir;
namespace fs = std::filesystem;

void check(bool ok, const string &message) {
    if (!ok) throw std::runtime_error(message);
}

Design counter() {
    Design design;
    Unit module{"module", "mod.Counter", "Counter"};
    module.decls = {
        {"parameter", "p.width", {{"name", "WIDTH"}, {"default", "8"}}},
        {"register", "r.value", {{"name", "value"}, {"type", "Int<WIDTH>"}}},
        {"tick", "t.advance"},
        {"query", "q.read", {{"name", "readValue"}, {"type", "Int<WIDTH>"}}}
    };
    module.decls[1].reset = Code{"value = 0;"};
    module.decls[2].body = Code{"value.setnext(value.get() + 1);"};
    module.decls[3].body = Code{"return value.get();"};
    design.document.units.push_back(std::move(module));
    design.document.entry = Entry{"Counter"};
    return design;
}

void write(const fs::path &target, const vector<string> &lines) {
    fs::create_directories(target.parent_path());
    std::ofstream file(target);
    file.exceptions(std::ios::failbit | std::ios::badbit);
    for (const auto &line : lines) {
        file << line;
        if (line.empty() || line.back() != '\n') file << '\n';
    }
}

void generate(const Design &design, int width, const fs::path &output) {
    auto project = elaborate(design, {}, VulComponentBackend::RTL);
    auto &top = *project.top_module_instance;
    check(groupModuleDefinitions(project.top_module_instance).size() == 1, "Counter module group");
    check(top.registers.at(0).signature.uint_length == width &&
          top.queries.at("readValue").ret_type.uint_length == width, "Counter width");
    auto codes = rtlgen::genModuleRTL(top, project.global_configlib, project.global_bundlelib,
                                      project.global_helper_codes);
    const auto logic = output / emission::rtlConcreteHlsPath(top);
    if (!codes.config_header.empty()) write(logic.string() + ".config.hpp", codes.config_header);
    write(logic, codes.logic_hls_codes);
    auto result = rtlgen::appendLogicRTL(codes, top, logic.string(), fs::absolute("vullib").string());
    check(result.ok, result.error);
    write(output / emission::rtlConcreteSvPath(top), codes.rtl_skeleten_codes);
}

void harness() {
    auto design = counter();
    auto &doc = design.document;
    auto &nodes = doc.units[0].decls;
    nodes.push_back({"bool_parameter", "enable", {{"name","EN"}, {"default","false"}}});
    nodes.push_back({"type_parameter", "elem", {{"name","T"}, {"default","uint8_t"}}});
    nodes.push_back({"option_parameter", "mode", {{"name","MODE"}, {"default","NORMAL"}}});
    nodes.back().items = {"NORMAL", "FAST"};
    nodes.push_back({"export_type", "word", {{"name","Word"}, {"type","Int<WIDTH>"}}});
    Unit harness{"harness", "run"};
    harness.actuals = {{"WIDTH","int","6 + 3"}, {"EN","bool","true"},
                       {"T","type","uint16_t"}, {"MODE","option","FAST"}};
    harness.includes = {"cstdio", "cstdlib"};
    harness.decls = {{"query", "read", {{"name","readValue"}, {"type","TYPEOF(top, Word)"}}},
                     {"simulation", "main"}};
    harness.decls.back().body = Code{"sim_nextcycle();"};
    doc.entry->harness = harness.id;
    doc.units.push_back(std::move(harness));
    auto result = elaborate(design);
    const auto &args = result.top_module_instance->bindings;
    check(args.parameters.at("WIDTH") == 9 && args.parameters.at("EN") == 1 && args.booleans.contains("EN") &&
          args.types.at("T") == "uint16_t" && args.options.at("MODE") == "FAST", "harness actuals");
    check(result.sim_top && result.test_harness.queries.at("readValue").ret_type.uint_length == 9 &&
          result.test_harness.includedHeaders == doc.units.back().includes, "test port export binding");
    doc.units.back().actuals[0].value = "12";
    check(elaborate(design).test_harness.queries.at("readValue").ret_type.uint_length == 12 &&
          result.test_harness.queries.at("readValue").ret_type.uint_length == 9, "independent harness builds");
}

void providers() {
    auto design = counter();
    design.document.units[0].decls.push_back({"instance", "child", {{"module","Child"}, {"name","part"}}});
    auto &unit = design.document.units[0];
    auto mismatch = [&](const string &) -> optional<UnitView> { return UnitView{unit, design.environment}; };
    try {
        elaborate(design, {}, VulComponentBackend::RTL, {}, nullptr, mismatch);
    } catch (const VulException &e) {
        if (string(e.what()).find("IR_IMPORT") != string::npos) return;
        throw;
    }
    throw std::runtime_error("unit provider name mismatch accepted");
}

void headerBindings() {
    auto design = counter();
    Unit header{"header", "shared"};
    header.decls = {
        {"alias", "a.word", {{"name", "Words"}, {"type", "Int<BITS>"}}},
        {"config", "c.bits", {{"name", "BITS"}, {"value", "12"}}},
        {"config", "c.enable", {{"name", "ENABLED"}, {"value", "true"}}},
        {"helper", "h.code"}
    };
    header.decls.front().dims = vector<string>{"BITS + 1"};
    header.decls.back().body = Code{"inline unsigned bits() {\n    return BITS; }"};
    auto &source = design.environment.sources[header.id];
    source.file = "header.uh";
    source.code["h.code"] = {{8, 4}, {9, 1}};
    design.document.units.push_back(std::move(header));
    Project project;
    check(project.execute(ReplaceDesign{design}).ok(), "load shared header");
    auto analysis = project.analyze();
    check(analysis.ok(), analysis.status.message);
    const auto &bound = analysis.project;
    const auto &words = bound.global_bundlelib.at(0);
    check(words.is_alias && words.name == "Words" && words.members.at(0).type.uint_length == 12 &&
          words.members.at(0).dims == vector<ConfigRealValue>{13}, "alias uses later constant");
    check(bound.global_booleans.contains("ENABLED") && !bound.global_booleans.contains("BITS") &&
          bound.global_configlib.at("ENABLED") == 1, "header bool kind");
    const auto &debug = bound.global_helper_debug;
    check(bound.global_helper_codes.size() == 2 && debug.size() == 2 && debug[0].file == source.file &&
          debug[0].line == 9 && debug[0].column == 5 && debug[1].line == 10 && debug[1].column == 2,
          "header helper source locations");

    Unit duplicate{"header", "other", {}, {{"config", "dup.bits", {{"name", "BITS"}, {"value", "12"}}}}};
    check(project.execute(AddUnit{duplicate}).ok(), "store conflicting headers");
    auto rejected = project.analyze();
    check(rejected.state == ProjectState::Editable && rejected.status.code == ErrorCode::IR_SEMANTIC &&
          rejected.status.node_id == "dup.bits", "duplicate header symbol location: " + rejected.status.message);
}

void headersAndAssets(const string &work) {
    auto design = counter();
    auto &doc = design.document;
    doc.units.push_back({"header", "later", {}, {{"config", "c.width", {{"name","BITS"}, {"value","BASE + 1"}}}}, {"first"}});
    doc.units.push_back({"header", "first", {}, {{"config", "c.base", {{"name","BASE"}, {"value","11"}}}}});
    auto &decls = doc.units[0].decls;
    decls[0].attrs["default"] = "BITS";
    doc.imports.push_back({"asset", "contents"});
    auto &branch = decls.emplace_back("when", "gate", std::map<string,string>{{"expr","false"}});
    branch.decls = {{"rom", "table", {{"name","table"}, {"size","32"}, {"data_width","8"}, {"init","contents"}}}};
    auto build = [&] { return elaborate(design, {}, VulComponentBackend::RTL); };
    auto top = build().top_module_instance;
    check(top->roms.empty() && top->registers.at(0).signature.uint_length == 12, "header ordering or inactive ROM");
    branch.attrs["expr"] = "true";
    bool rejected = false;
    try { build(); }
    catch (const VulException &e) { rejected = string(e.what()).find("IR_IMPORT") != string::npos; }
    check(rejected, "active ROM must require a bound resource");
    design.environment.project_dir = work;
    std::ofstream(work + "/image.hex") << "01\n";
    design.environment.assets["contents"] = "image.hex";
    check(build().top_module_instance->roms.at(0).init_path == "image.hex", "logical ROM resource");
}
} // namespace

int main(int argc, char **argv) try {
    check(argc == 2, "expected a temporary output directory");
    testVulirValidation();
    testVulirSpecialize();
    headerBindings();
    headersAndAssets(argv[1]);
    harness();
    providers();
    auto design = counter();
    fs::path out(argv[1]);
    generate(design, 8, out / "default");
    auto &module = design.document.units[0];
    module.id = "renamed";
    for (auto &node : module.decls) node.id = "new." + node.id;
    design.document.origins[module.id].push_back({"text", "missing.vul", {3, 7}, {3, 9}});
    generate(design, 8, out / "renamed");
    module.decls.front().attrs["default"] = "13";
    generate(design, 13, out / "wide");
    std::cout << "Native VULIR checks passed\n";
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
