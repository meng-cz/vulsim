#include "project.hpp"
#include "bind.hpp"
#include "validate.hpp"
#include "elaboration/session.hpp"
#include "instance_graph.h"
#include "navigation.hpp"

#include <algorithm>
#include <atomic>
#include <deque>

namespace vulir {

VulStaticProject elaborate(const Design &design, const vulcomponent::Imports &imports,
                           VulComponentBackend component_backend, const string &library,
                           std::ostream *explain, UnitLookup fallback, vulcomponent::PackageReader packages,
                           const vector<Binding> &topActuals, EffectiveActuals *effective,
                           detail::Archive *archive, std::ostream *events) {
    const auto &doc = design.document;
    validate(doc);
    if (!doc.entry) raiseDiagnostic(failure(ErrorCode::IR_ENTRY, "Select a top module", "/entry"));
    for (size_t index = 0; index < doc.imports.size(); ++index) {
        const auto &[kind, slot] = doc.imports[index];
        if (kind == "asset") continue; // Bound lazily at each active ROM.
        auto it = imports.slots.find(slot);
        if (it == imports.slots.end() || it->second != kind)
            raiseDiagnostic(failure(ErrorCode::IR_IMPORT, "unbound " + kind + " slot " + slot,
                                    "/imports/" + std::to_string(index) + "/slot"));
    }
    const bool is_sim = doc.entry->harness.has_value();
    if (!is_sim && component_backend == VulComponentBackend::Simulation)
        raiseDiagnostic(failure(ErrorCode::IR_ENTRY, "Simulation requires a harness", "/entry/harness"));

    VulStaticProject project;
    project.project_dir_path = design.environment.project_dir;
    optional<UnitView> harness;
    std::map<string, const Unit *> modules;
    for (const auto &unit : doc.units) {
        if (unit.kind == "module") {
            if (imports.candidates.contains(unit.name))
                raiseDiagnostic(failure(ErrorCode::IR_IMPORT, "Component module " + unit.name +
                                        " conflicts with project module", locate(doc, unit.id).path + "/name"));
            modules.emplace(unit.name, &unit);
        }
        if (unit.id == doc.entry->harness) harness.emplace(unit, design.environment);
    }
    std::unordered_map<string,string> paths;
    std::map<string, UnitView> resolved;
    std::map<string, UnitBundle> owned;
    auto lookup = [&](const string &name) -> optional<UnitView> {
        if (auto found = resolved.find(name); found != resolved.end()) return found->second;
        auto it = modules.find(name);
        auto result = it != modules.end() ? optional<UnitView>{{*it->second, design.environment}} :
                      fallback ? fallback(name) : std::nullopt;
        if (!result) return {};
        if (it == modules.end()) {
            auto key = projectSourceKey(name);
            if (result->unit.kind != "module" || result->unit.name != name) {
                auto error = failure(ErrorCode::IR_IMPORT, "expected module " + name, {}, result->unit.id);
                error.sourceKey = key;
                raiseDiagnostic(std::move(error));
            }
            validateSourceUnit(result->unit,key);
            const auto &bundle = owned.emplace(name, UnitBundle::own(key, *result)).first->second;
            result.emplace(bundle.view());
        }
        paths.emplace(name, result->source().file);
        resolved.emplace(name, *result);
        return result;
    };
    vulcomponent::BuildSession session(project, imports, component_backend, lookup, std::move(packages), archive);
    // Public package headers may define types referenced by project headers.
    if (!imports.candidates.empty()) {
        std::deque<string> pending{doc.entry->top};
        std::set<string> visited{doc.entry->top};
        while (!pending.empty()) {
            auto source = lookup(pending.front());
            pending.pop_front();
            if (!source) continue;
            for (const auto &name : unconditionalChildren(source->unit)) {
                if (!visited.insert(name).second) continue;
                if (imports.candidates.contains(name)) session.load(name);
                else pending.push_back(name);
            }
        }
    }
    bindHeaders(project, design);
    auto top_arguments = bindTopArguments(harness, topActuals, project, !imports.report.empty());
    auto top_instance = std::make_shared<VulStaticModuleInstance>();
    top_instance->module_name = doc.entry->top;
    if (is_sim) top_instance->instance_path = {"sim", "top"};
    else top_instance->instance_path = {"top"};
    const auto instance_count = session.elaborate(top_instance, top_arguments, library);
    if (effective) {
        const auto &args = top_instance->bindings;
        for (const auto &[key, value] : args.parameters)
            (*effective)[key] = {args.booleans.contains(key) ? "bool" : "int", std::to_string(value)};
        for (const auto &[key, value] : args.types) (*effective)[key] = {"type", value};
        for (const auto &[key, value] : args.options) (*effective)[key] = {"option", value};
        for (const auto &arg : topActuals) effective->at(arg.name).request = true;
        if (harness) for (const auto &arg : harness->unit.actuals) effective->at(arg.name).harness = true;
    }
    if (harness) {
        VulErrorContextGuard guard("binding test ports from " + harness->source().file);
        project.test_harness = bindHarness(*harness, project);
    }
    if (events) {
        *events << "Successfully parsed project. Summary:\n";
        for (const auto &[name,file] : paths) *events << "  [" << name << "]: " << file << '\n';
        for (const auto &[name,files] : project.used_components) {
            const auto &package = *project.components.at(name);
            *events << "  [" << package.module << "]: component " << package.origin.string() << '\n';
        }
        *events << "Instance hierarchy:\n";
    }
    vector<pair<shared_ptr<VulStaticModuleInstance>, size_t>> dfs_stack;
    bool has_stages = false;
    dfs_stack.reserve(64);
    dfs_stack.push_back({top_instance, 1});
    while (!dfs_stack.empty()) {
        auto [node, depth] = dfs_stack.back();
        dfs_stack.pop_back();
        for (const auto &tick : node->tick_blocks)
            has_stages |= !tick.staged_pipeline.empty();

        if (events) {
            *events << string(depth, ' ') << node->concatInstancePath("::",true) << " [" << node->module_name << "]";
            if (auto selected = project.selection(*node)) *events << " " << selected->implementation.source.string();
            *events << '\n';
        }
        for (size_t i = node->children.size(); i > 0; --i) {
            dfs_stack.push_back({node->children[i - 1], depth + 1});
        }
    }
    if (events) *events << "Total instances: " << instance_count << "\n";

    if (!is_sim && !has_stages) {
        if (events) *events << "No main file provided, skipping simulation setup.\n";
        session.finish();
        return project;
    }

    // A hardware-only build still needs the same action/port checks and
    // local logic order. Represent open top-level pins with synthetic routes.
    if (events) *events << "Setting up transaction hierarchy and update sequence...\n";

    shared_ptr<VulStaticModuleInstance> fake_main = std::make_shared<VulStaticModuleInstance>();
    fake_main->instance_path = {"sim", "main"};
    fake_main->module_name = "TestMain";
    fake_main->instance_id = instance_count + 1;
    fake_main->tick_blocks.push_back(VulTickBlock());

    auto &sim_top = project.sim_top;
    sim_top = std::make_shared<VulStaticModuleInstance>();
    sim_top->instance_path = {"sim"};
    sim_top->module_name = "SimTop";
    if (harness) sim_top->filepath = harness->source().file;
    sim_top->instance_id = instance_count + 2;
    sim_top->tick_blocks.push_back(VulTickBlock());

    for (const auto &req_entry: project.top_module_instance->requests) {
        fake_main->services[req_entry.first] = req_entry.second;
        VulLogicBlock logic_block;
        logic_block.block_id = fake_main->services.size();
        logic_block.with_priority = false;
        fake_main->serv_logic_blocks[req_entry.first] = logic_block;
        VulReqServConnection conn;
        conn.req_instance = "top";
        conn.req_name = req_entry.first;
        conn.serv_instance = "main";
        conn.serv_name = req_entry.first;
        sim_top->req_connections.push_back(conn);
    }
    for (const auto &serv_entry: project.top_module_instance->services) {
        // CR-S services already have a hardware caller inside the top module.
        // Do not invent a second TestMain caller for these internal transactions.
        if (project.top_module_instance->child_driven_ports.contains(serv_entry.first)) continue;
        fake_main->requests[serv_entry.first] = serv_entry.second;
        // Only bound test requests can demand an immediate result. Other
        // service pins still participate in the module's local logic order.
        if (!has_stages || !is_sim || project.test_harness.requests.contains(serv_entry.first))
            fake_main->tick_blocks[0].external_requests.push_back(serv_entry.first);
        VulReqServConnection conn;
        conn.req_instance = "main";
        conn.req_name = serv_entry.first;
        conn.serv_instance = "top";
        conn.serv_name = serv_entry.first;
        sim_top->req_connections.push_back(conn);
    }

    VulStaticInstanceDecl main_decl;
    main_decl.name = "main";
    main_decl.module_name = "TestMain";
    sim_top->instances["main"] = main_decl;
    VulStaticInstanceDecl top_decl;
    top_decl.name = "top";
    top_decl.module_name = project.top_module_instance->module_name;
    sim_top->instances["top"] = top_decl;

    sim_top->children.push_back(fake_main);
    sim_top->children.push_back(project.top_module_instance);

    fake_main->parent = sim_top;
    if (is_sim) project.top_module_instance->parent = sim_top;

    // The project subtree was expanded before validation. Only the harness is new.
    materializeLocalConnections(*sim_top);
    auto &callbacks = project.test_harness.callback_order;
    for (const auto &name : project.test_harness.service_order) {
        auto it = fake_main->services.find(name);
        if (it == fake_main->services.end()) continue; // Diagnosed during harness binding.
        for (uint32_t idx = 0; idx < it->second.array_size; ++idx) callbacks.push_back({{name, idx}});
    }
    setupUpdateSequence(sim_top, callbacks, explain, !is_sim);
    if (!is_sim) sim_top.reset();

    session.finish();
    if (events) *events << "Setup complete.\n";

    return project;
}

Analysis Project::analyze() const { return analyze({}); }

Analysis Project::analyze(const BuildOptions &options) const {
    // An explicit entry must take precedence even if the stored entry
    // refers to a unit the user has just removed.
    optional<Design> selected;
    if (options.entry) {
        selected = design_;
        selected->document.entry = options.entry;
    }
    const auto &input = selected ? *selected : design_;
    const auto &doc = input.document;
    const auto backend = options.backendFor(doc);
    static std::atomic<uint64_t> nextRequest{1};
    Analysis result;
    result.revision = revision();
    result.requestId = nextRequest.fetch_add(1, std::memory_order_relaxed);
    result.entry = doc.entry;
    try {
        auto imports = options.imports;
        imports.target.backend = backend == VulComponentBackend::Simulation ? "sim" : "rtl";
        imports.target.release = options.release;
        imports.target.route = backend == VulComponentBackend::RTL && options.circt ? "circt" : "native";
        result.target = imports.target;
        result.project = elaborate(input, imports, backend, options.library, options.explain, freshLookup(), options.packages,
                                   options.topActuals, &result.actuals, options.archive, options.events);
        // Use the real expanded hierarchy, so inactive WHENs, unused
        // versions and instances of package-private modules don't count.
        std::set<string> reached;
        vector<const VulStaticModuleInstance *> stack{result.project.top_module_instance.get()};
        while (!stack.empty()) {
            const auto *instance = stack.back();
            stack.pop_back();
            if (!result.project.selection(*instance)) reached.insert(instance->module_name);
            for (const auto &child : instance->children) stack.push_back(child.get());
        }
        for (const auto &unit : doc.units) {
            if (unit.kind != "module") continue;
            (reached.contains(unit.name) ? result.reachable : result.unreachable).push_back(unit.id);
        }
        if (options.require_reachable && !result.unreachable.empty()) {
            const auto &id = result.unreachable.front();
            result.status = failure(ErrorCode::IR_UNREACHABLE, "Unreachable module " + id, locate(doc, id).path, id);
        } else result.state = ProjectState::Valid;
    } catch (const std::exception &error) {
        result.status = diagnose(doc, error, ErrorCode::IR_SEMANTIC);
    }
    return result;
}

Diagnostic Project::check(CheckLevel level) const { return check(level, {}); }

Diagnostic Project::check(CheckLevel level, const BuildOptions &options) const {
    switch (level) {
        case CheckLevel::Format: return checkFormat();
        case CheckLevel::Syntax:
            if (options.entry) {
                auto doc = document();
                doc.entry = options.entry;
                return vulir::checkSyntax(doc);
            }
            return checkSyntax();
        case CheckLevel::Semantics: return analyze(options).status;
        case CheckLevel::Synthesizability: {
            auto status = failure(ErrorCode::IR_UNSUPPORTED, "Standalone synthesizability checking is not implemented");
            status.phase = Phase::Synthesis;
            return status;
        }
    }
    return failure(ErrorCode::IR_UNSUPPORTED, "Unknown check level");
}
} // namespace vulir
