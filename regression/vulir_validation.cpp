// Exercise structural validation without a parser, files, or an elaborator.
#include "vulir/validate.hpp"
#include "errormsg.hpp"

#include <stdexcept>

namespace {
using namespace vulir;

void reject(const Document &doc, const string &code, const string &pointer) {
    const auto result = checkSyntax(doc);
    if (result.ok() || code != result.name() || result.message.empty() ||
        (result.path.find(pointer) == string::npos && result.message.find(pointer) == string::npos))
        throw std::runtime_error("Unexpected diagnostic " + string(result.name()) + " at " + result.path);
    try {
        validate(doc);
    } catch (const VulException &error) {
        const auto detail = diagnose(doc, error, ErrorCode::IR_SEMANTIC);
        if (detail.code != result.code || detail.path != result.path || detail.message != result.message)
            throw std::runtime_error("Inconsistent throwing and non-throwing diagnostics");
        const string message = error.what();
        if (message.find(code) != string::npos && message.find(pointer) != string::npos) return;
        throw std::runtime_error("Expected " + code + " at " + pointer + ", got " + message);
    }
    throw std::runtime_error("Expected rejection " + code + " at " + pointer);
}

Document module(vector<Node> decls) {
    return Document{{Unit{"module", "top", "Top", std::move(decls)}}};
}

void expect(const Diagnostic &d, ErrorCode code, const string &path,
            const string &unit = {}, const string &node = {}) {
    if (d.code != code || d.number() != static_cast<int>(code) || d.ok() != (code == ErrorCode::OK) ||
        d.path != path || d.unit_id != unit || d.node_id != node || d.message.empty() != d.ok())
        throw std::runtime_error("Unexpected " + string(d.name()) + " for " + d.unit_id + "/" + d.node_id +
                                 " at " + d.path + " (" + d.message + ")");
}

void checkEditing() {
    using enum ErrorCode;
    auto draft = [](const Document &doc, ErrorCode code, const string &path,
                    const string &unit = {}, const string &node = {}) {
        expect(checkFormat(doc), OK, "");
        expect(checkSyntax(doc), code, path, unit, node);
    };
    draft({}, IR_SCHEMA, "/units");
    draft(Document{{Unit{"harness", "tb"}}}, IR_SCOPE, "/units/0/decls", "tb");
    auto doc = module({});
    doc.entry = Entry{"Other", "tb"};
    draft(doc, IR_ENTRY, "/entry/top");
    doc.entry->top = "Top";
    draft(doc, IR_ENTRY, "/entry/harness");
    doc.entry.reset();
    doc.units.push_back({"header", "h1", "", {}, {"h2"}});
    draft(doc, IR_HEADER, "/units/1/requires/0", "h1");
    doc.units.push_back({"header", "h2", "", {}, {"h1"}});
    draft(doc, IR_HEADER, "/units/2/requires/0", "h2");
    draft(module({{"tick", "t"}}), IR_SCHEMA, "/units/0/decls/0/body", "top", "t");
    draft(module({{"interface", "api"}, {"use_version", "pick", {{"name", "later"}}}}),
          IR_VERSION, "/units/0/decls/1/name", "top", "pick");
    draft(module({{"service", "s", {{"name", "send"}, {"ready", "true"}}}}),
          IR_HANDSHAKE, "/units/0/decls/0/ready", "top", "s");
    Node link{"connect", "c", {{"mode", "cr_cs"}}};
    draft(module({link}), IR_CONNECT, "/units/0/decls/0/from", "top", "c");
    link.from = Endpoint{"send"};
    draft(module({link}), IR_CONNECT, "/units/0/decls/0/from/child", "top", "c");
    link.from->child = Child{"grid", {"$", "?"}};
    link.to = Endpoint{"receive", Child{"peer", {"$+1", "VALUEOF(cells[clog2(1'024)], Width)"}}};
    Node reg{"register", "r", {{"name", "x"}, {"type", "T"}}};
    reg.dims = vector<string>{"1'024", "VALUEOF(cells[clog2(0x1'0)], Width)"};
    expect(checkSyntax(module({reg, link})), OK, "");
    for (const auto axis : {"3)", "3]", "3}", "3][4]", "([0)]", "x{y", "a,b", "f(2", "\"unterminated"}) {
        reg.dims->at(1) = axis;
        link.to->child->indices.at(1) = axis;
        draft(module({reg}), IR_SCHEMA, "/units/0/decls/0/dims/1", "top", "r");
        draft(module({link}), IR_CONNECT, "/units/0/decls/0/to/child/indices/1", "top", "c");
    }
    Node fixed{"pipeline", "p", {{"name", "pipe"}, {"latency", "1"}}};
    fixed.body = Code{};
    draft(module({fixed}), IR_PIPE, "/units/0/decls/0/endpoints", "top", "p");
    fixed.endpoints = {{"state", "st", {{"name", "x"}, {"type", "T"}}}};
    draft(module({fixed}), IR_STAGE, "/units/0/decls/0/endpoints/0", "top", "st");

    Node when{"when", "off", {{"expr", "false"}}};
    when.decls = {{"instance", "child", {{"name", "x"}, {"module", "Other"}}}};
    auto &child = when.decls.front();
    child.bindings = {{"N", "param", "1"}, {"N", "param", "2"}};
    const string pos = "/units/0/decls/0/decls/0";
    draft(module({when}), IR_BIND, pos + "/bindings/1/name", "top", "child");
    const auto duplicate = checkSyntax(module({when}));
    if (duplicate.phase != Phase::Structure || duplicate.severity() != "error" ||
        duplicate.related != vector<string>{pos + "/bindings/0/name"})
        throw std::runtime_error("Missing related binding location");
    child.bindings.clear();
    child.attrs["bad/key~"] = "1";
    expect(checkFormat(module({when})), IR_SCHEMA, pos + "/bad~1key~0", "top", "child");
    child.attrs.erase("bad/key~");
    child.reset = Code{};
    expect(checkFormat(module({when})), IR_SCHEMA, pos + "/reset", "top", "child");
    child.reset.reset();
    child.id = "off";
    expect(checkFormat(module({when})), IR_ID, pos + "/id", "top", "off");
    const auto collision = checkFormat(module({when}));
    if (collision.phase != Phase::Format || collision.related != vector<string>{"/units/0/decls/0/id"})
        throw std::runtime_error("Missing original ID location");
    child.id = "child";
    child.attrs.erase("module");
    expect(checkFormat(module({when})), IR_SCHEMA, pos + "/module", "top", "child");
    child.kind = "new_kind";
    expect(checkFormat(module({when})), IR_SCHEMA, pos + "/kind", "top", "child");
}

void checkLocations() {
    using enum ErrorCode;
    Node stage{"stage", "step", {{"name", "step"}}};
    stage.body = Code{};
    stage.states.push_back({"state", "age", {{"name", "age"}, {"type", "T"}}});
    Node pipe{"staged_pipeline", "pipe", {{"name", "pipe"}}};
    pipe.decls.push_back(stage);
    auto doc = module({pipe});
    expect(checkSyntax(doc), OK, "");
    const string path = "/units/0/decls/0/decls/0/states/0";
    doc.origins["age"] = {{"text", "source.vul", {4, 2}, {4, 1}}};
    expect(checkSyntax(doc), IR_ORIGIN, "/origins/age/0/end", "top", "age");
    doc.origins.clear();
    {
        VulErrorContextGuard outside("binding top Top module.vul");
        VulErrorContextGuard inside("VULIR age at source.vul:5:3");
        const VulException error("arbitrary diagnostic text with VULIR pipe");
        expect(diagnose(doc, error, IR_SEMANTIC), IR_SEMANTIC, path, "top", "age");
    }
    expect(diagnose(doc, std::runtime_error("VULIR age")), IR_INTERNAL, "");
    doc.units[0].decls[0].decls[0].states[0].id = "top";
    expect(checkSyntax(doc), IR_ID, path + "/id", "top", "top");
    try {
        validateUnit(doc.units[0]);
        throw std::runtime_error("Standalone validation lost duplicate unit ID");
    } catch (const VulException &error) {
        expect(diagnose(doc, error), IR_ID, path + "/id", "top", "top");
    }
}

void checkProject() {
    Node simulation{"simulation", "run"};
    simulation.body = Code{};
    Unit main{"harness", "main", "", {simulation}};
    main.actuals = {{"N", "int", "4 + 5"}};
    // Import slots and object ids have different namespaces. A text URI
    // carries provenance only. Validation must not read this file.
    auto base = module({{"rom", "data", {{"name", "rom"}, {"size", "N"}, {"data_width", "32"}, {"init", "data"}}}});
    base.units.push_back({"header", "early", "", {}, {"dep"}});
    base.units.push_back({"header", "first"});
    base.units.push_back({"header", "dep"});
    base.units.push_back({"header", "last"});
    base.units.push_back({"component_interface", "comp", "FIFO"});
    base.units.push_back(main);
    base.imports = {{"asset", "data"}, {"component", "lib"}};
    base.entry = Entry{"Top", "main"};
    base.origins["data"] = {
        {"text", "absent.vul", {2, 8}, {3, 1}},
        {"graph", "graph:main", {}, {}, "rom1", "/init"}
    };
    validate(base);
    if (headerOrder(base) != vector<size_t>{2, 3, 1, 4})
        throw std::runtime_error("header order did not respect dependencies and original unit order");

    auto bad = [&](const string &error, const string &pointer, auto change) {
        Document copy = base;
        change(copy);
        reject(copy, error, pointer);
    };
    bad("IR_SCHEMA", "/format", [](auto &d) { d.format = "Vul"; });
    bad("IR_SCHEMA", "/version", [](auto &d) { d.version = "0.2"; });
    bad("IR_SCHEMA", "/dialect", [](auto &d) { d.dialect = "other"; });
    bad("IR_SCHEMA", "/units", [](auto &d) { d.units.clear(); });
    bad("IR_ID", "/units/0/id", [](auto &d) { d.units.front().id = "_bad"; });
    bad("IR_ID", "/units/1/id", [](auto &d) { d.units[1].id = string(129, 'a'); });
    bad("IR_ID", "first at /units/0/decls/0/id", [](auto &d) { d.units[1].id = "data"; });
    bad("IR_HEADER", "/requires", [](auto &d) { d.units[1].dependencies = {"main"}; });
    bad("IR_HEADER", "/requires", [](auto &d) { d.units[1].dependencies = {"dep", "dep"}; });
    bad("IR_HEADER", "/units", [](auto &d) { d.units[3].dependencies = {"early"}; });
    bad("IR_ENTRY", "/entry/top", [](auto &d) { d.entry->top = "FIFO"; });
    bad("IR_ENTRY", "/entry/harness", [](auto &d) { d.entry->harness = "comp"; });
    bad("IR_ENTRY", "/name", [](auto &d) { d.units.push_back({"module", "other", "Top"}); });
    bad("IR_IMPORT", "/imports/1/slot", [](auto &d) { d.imports[1].slot = "data"; });
    bad("IR_IMPORT", "/init", [](auto &d) { d.imports[0].kind = "library"; });
    bad("IR_ORIGIN", "/origins/none", [](auto &d) { d.origins["none"] = d.origins.at("data"); });
    bad("IR_ORIGIN", "/origins/data", [](auto &d) { d.origins["data"].clear(); });
    bad("IR_ORIGIN", "/origins/data/0", [](auto &d) { d.origins["data"][0].end = {2, 7}; });
    bad("IR_ORIGIN", "/origins/data/1", [](auto &d) { d.origins["data"][1].field = "/key~2"; });
    bad("IR_BIND", "/actuals/1/name", [](auto &d) { d.units.back().actuals.push_back({"N", "type", "T"}); });
    bad("IR_SCHEMA", "/actuals/0/form", [](auto &d) { d.units.back().actuals.front().form = "param"; });
    bad("IR_SCHEMA", "/includes/0", [](auto &d) { d.units.back().includes = {"<cstdio>"}; });
    bad("IR_SCOPE", "/decls/2/name", [](auto &d) {
        auto &ports = d.units.back().decls;
        ports.push_back({"request", "a", {{"name", "send"}}});
        ports.push_back({"request", "b", {{"name", "send"}}});
    });
    bad("IR_SCOPE", "/decls", [](auto &d) { d.units.back().decls.clear(); });
    bad("IR_SCOPE", "/decls", [simulation](auto &d) mutable {
        simulation.id = "again";
        d.units.back().decls.push_back(simulation);
    });
    bad("IR_SCOPE", "/decls", [](auto &d) { d.units[5].decls.push_back({"interface", "wrapped"}); });
}

void checkSelection() {
    Node lane{"instance", "lane", {{"name", "u"}, {"module", "Missing"}}};
    lane.bindings = {{"STEP", "coord", "0"}};
    lane.dims = vector<string>{"N"};
    Node when{"when", "conditional", {{"expr", "false"}}};
    when.decls.push_back(lane);
    Node alternate{"version", "alt", {{"name", "other"}}};
    alternate.decls.push_back(when);
    const auto base = module({{"interface", "api"}, {"use_version", "use", {{"name", "selected"}}},
                              {"version", "selected", {{"name", "selected"}}}, alternate});
    validate(base);
    // Structural errors under unselected versions and disabled WHENs still fail.
    auto bad = [&](const string &error, const string &pointer, auto change) {
        Document copy = base;
        change(copy.units.front().decls);
        reject(copy, error, pointer);
    };
    bad("IR_VERSION", "/1/name", [](auto &nodes) { nodes[1].attrs["name"] = "missing"; });
    bad("IR_VERSION", "/3/name", [](auto &nodes) { nodes[3].attrs["name"] = "selected"; });
    bad("IR_SCOPE", "/decls/0", [lane](auto &nodes) { nodes[0].decls.push_back(lane); });
    bad("IR_ID", "/3/decls/0/decls/0/id", [](auto &nodes) { nodes[3].decls[0].decls[0].id = "selected"; });
    bad("IR_SCOPE", "/3/decls/0", [](auto &nodes) { nodes[3].decls[0].decls.push_back({"request", "q", {{"name", "q"}}}); });
    bad("IR_BIND", "/bindings/1/name", [](auto &nodes) {
        nodes[3].decls[0].decls[0].bindings.push_back({"STEP", "param", "1"});
    });
}

void checkNodes() {
    reject(module({{"unknown", "n"}}), "IR_SCHEMA", "/kind");
    reject(module({{"register", "r", {{"name", "x"}}}}), "IR_SCHEMA", "/type");
    reject(module({{"alias", "a", {{"name", "Word"}, {"type", "  \t"}}}}), "IR_SCHEMA", "/type");
    reject(module({{"wire", "w", {{"name", "w"}, {"type", "T"}, {"ports", "1"}}}}), "IR_SCHEMA", "/ports");
    Node reg{"register", "r", {{"name", "x"}, {"type", "T"}, {"ports", "=1"}}};
    reject(module({reg}), "IR_SCHEMA", "/ports");
    reg.attrs["ports"] = "W == 1 ? 2 : 3";
    reg.dims = vector<string>{"VALUEOF(cells[0], Width)", "N"};
    validate(module({reg, {"require", "rule", {{"expr", "N > 0"}, {"message", "=test"}}}}));
    reg.dims = vector<string>{"2, 3"};
    reject(module({reg}), "IR_SCHEMA", "/dims/0");
    reg.dims = vector<string>{"VALUEOF(cells[0]", "Width)"};
    reject(module({reg}), "IR_SCHEMA", "/dims/0");
    Node keyed{"set", "keys", {{"name", "keys"}, {"key", "Tag"}}};
    keyed.hash = KeyHash{"uint32_t", "key.id;"};
    reject(module({keyed}), "IR_SCHEMA", "/hash");
    Node service{"service", "s", {{"name", "go"}, {"ready", "true"}}};
    reject(module({service}), "IR_HANDSHAKE", "/ready");
    service.body = Code{};
    validate(module({service}));
    service.handshake = false;
    reject(module({service}), "IR_HANDSHAKE", "/ready");
    service.handshake = true;
    service.attrs.erase("ready");
    reject(module({service}), "IR_HANDSHAKE", "/ready");
    service.handshake.reset();
    service.body->lang = "other";
    reject(module({service}), "IR_SCHEMA", "/body/lang");
    service.body = Code{string("x\0y", 3)};
    reject(module({service}), "IR_SCHEMA", "/body/text");
    service.body = Code{};
    service.fields = {{"arg", "x", "T"}, {"resp", "x", "T"}};
    reject(module({service}), "IR_SCHEMA", "/fields/1");
    service.kind = "service_impl";
    reject(module({service}), "IR_SCHEMA", "/fields");
    service.fields.clear();
    service.attrs["ready"] = "=x";
    reject(module({service}), "IR_SCHEMA", "/ready");

    Node option{"option_parameter", "mode", {{"name", "MODE"}, {"default", "FAST"}}};
    option.items = {"SLOW"};
    reject(module({option}), "IR_SCHEMA", "/default");
    option.items = {"FAST", "FAST"};
    reject(module({option}), "IR_SCHEMA", "/items/1");

    Node link{"connect", "link", {{"mode", "cr_r"}}};
    link.from = Endpoint{"push", Child{"mesh", {"$", "?"}}};
    link.to = Endpoint{"out"};
    validate(module({link}));
    link.attrs["mode"] = "cr_cs";
    reject(module({link}), "IR_CONNECT", "/to");
    link.to->child = Child{"other", {"VALUEOF(cells[0], Id)"}};
    validate(module({link}));
    link.to->child->indices = {"0][1"};
    reject(module({link}), "IR_CONNECT", "/to/child/indices/0");
    Node async{"connect_async", "cdc"};
    async.left = AsyncRef{"rx"};
    async.right = AsyncRef{"", {}, "queue", "deq"};
    validate(module({async}));
    async.right->port = "rx";
    reject(module({async}), "IR_CONNECT", "/right");
}

void checkPipeline() {
    Node fixed{"pipeline", "pipe", {{"name", "p"}}};
    fixed.body = Code{};
    fixed.endpoints = {{"request_at", "read", {{"name", "r"}, {"stage", "S"}}}};
    validate(module({fixed}));
    fixed.endpoints.push_back({"oreg", "out", {{"name", "y"}, {"type", "T"}}});
    reject(module({fixed}), "IR_PIPE", "/latency");
    fixed.attrs["latency"] = "S + 1";
    fixed.endpoints.push_back({"ovalid", "valid", {{"name", "v"}}});
    reject(module({fixed}), "IR_PIPE", "/endpoints");
    fixed.endpoints.push_back({"ivalid", "enable", {{"name", "e"}}});
    validate(module({fixed}));
    fixed.endpoints.back().dims = vector<string>{};
    reject(module({fixed}), "IR_SCHEMA", "/dims");

    Node stage{"stage", "calculate", {{"name", "calc"}}};
    stage.body = Code{};
    stage.states.push_back({"state", "age", {{"name", "age"}, {"type", "T"}}});
    Node staged{"staged_pipeline", "pipe", {{"name", "p"}}};
    staged.decls.push_back(stage);
    validate(module({staged}));
    staged.endpoints = {fixed.endpoints.front()};
    reject(module({staged}), "IR_STAGE", "/endpoints/0");
    staged.endpoints = {{"ireg", "in", {{"name", "x"}, {"type", "T"}, {"ports", "1"}}}};
    reject(module({staged}), "IR_STAGE", "/ports");
    staged.endpoints.front().attrs.erase("ports");
    staged.decls.front().states.front().id = "in";
    reject(module({staged}), "IR_ID", "/states/0/id");
    staged.decls.front().states.front().kind = "pipevar";
    staged.decls.front().states.front().id = "var";
    reject(module({staged}), "IR_STAGE", "/states/0");
}
} // namespace

void testVulirValidation() {
    checkEditing();
    checkLocations();
    checkProject();
    checkSelection();
    checkNodes();
    checkPipeline();
}
