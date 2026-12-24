#include "session.hpp"
#include "project.h"
#include "component/package.hpp"
#include "elaboration/definition.hpp"
#include "module/declaration.hpp"
#include "module/instantiate.hpp"
#include "vulir/bind.hpp"
#include "vulir/validate.hpp"
#include "vulir/project.hpp"
#include "types/specialize.hpp"
#include "instance_graph.h"
#include "validate.hpp"
#include <fstream>
#include <deque>

namespace vulcomponent {
namespace {
string asyncKey(const Instance &m) {
    string key;
    for (const auto &[name, p] : m.async_ports)
        if (p.queue.empty()) key += name + ":" + p.type.toString() + ":" + std::to_string(p.width) + ";";
    return key;
}

void writeJson(const fs::path &path, const Json &value) {
    if (path.has_parent_path()) fs::create_directories(path.parent_path());
    std::ofstream out(path);
    if (!(out << value.dump(2) << '\n')) throw VulException("Cannot write " + path.string());
}

Json argumentSources(const Json &request, const VulArguments &args) {
    auto sources = Json::object();
    for (const auto *kind : {"parameters","types","options"})
        for (auto &[name,value] : request.at(kind).items())
            sources[name] = (args.values.contains(name) || args.types.contains(name) ||
                             args.options.contains(name)) ? "explicit" : "default";
    return sources;
}

void copyArtifact(const Package &pkg, const std::set<const Implementation *> &rules, const fs::path &out) {
    std::set<fs::path> paths;
    for (auto *impl : rules) {
        paths.insert(impl->source);
        for (auto files : {&impl->files.sources, &impl->files.support, &impl->private_modules})
            paths.insert(files->begin(), files->end());
    }
    for (const auto &file : paths) {
        fs::create_directories((out / file).parent_path());
        fs::copy_file(pkg.root / file, out / file);
    }
}
}

string Source::identity() const {
    if (owner) return owner->package->outputPath().string() + "/" + owner->implementation.id + "/" + name;
    if (package) return "component/" + name;
    return "project/" + name;
}

BuildSession::BuildSession(VulStaticProject &p, const Imports &i, VulComponentBackend backend,
                           vulir::UnitLookup find, PackageReader reader)
    : project(p), imports(i), lookup(std::move(find)), read_package(std::move(reader)),
      target(i.target), selector(i.test_instance) {
    target.backend = backend == VulComponentBackend::Simulation ? "sim" : "rtl";
    generators.options = imports.options;
}

UnitView BuildSession::packageUnit(const string &name, const fs::path &file, FileRole role,
                                   const Selection *model) {
    if (!read_package) throw VulException("E_DEPENDENCY: no unit provider for package " + name);
    const auto key = std::make_tuple(name, file, role, model ? model->implementation.id : string{});
    auto it = package_units.find(key);
    if (it == package_units.end()) {
        auto result = read_package(name, file, role, model);
        const auto &doc = result.document;
        const auto expected = role == FileRole::Header ? "header" :
                              role == FileRole::Interface ? "component_interface" : "module";
        if (doc.units.size() != 1 || doc.units.front().kind != expected ||
            (role != FileRole::Header && doc.units.front().name != name))
            vulir::raiseDiagnostic(vulir::failure(vulir::ErrorCode::IR_IMPORT, "mismatched package unit for " + name));
        vulir::validateUnit(doc.units.front(), role == FileRole::Implementation, &doc.origins);
        it = package_units.emplace(key, std::move(result)).first;
    }
    const auto &design = it->second;
    return {design.document.units.at(0), design.environment};
}

UnitView BuildSession::publicUnit(const Package &pkg, const fs::path &file) {
    return packageUnit(pkg.module, file.empty() ? pkg.root / pkg.interface_file : file,
                       pkg.single_file ? FileRole::Preview : FileRole::Interface);
}

PackagePtr BuildSession::load(const string &name) {
    imports.loadClosure(name, project.components, project.component_extractions);
    auto pkg = project.components.at(name);
    if (!headers.insert(name).second) return pkg;
    for (auto &[_,dep] : pkg->dependencies) load(dep.module);
    for (const auto &file : pkg->interface_headers) {
        VulErrorContextGuard guard("importing header of component " + pkg->origin.string());
        vulir::bindComponentHeader(project, packageUnit(name, pkg->root / file, FileRole::Header));
    }
    return pkg;
}

Source BuildSession::resolve(const string &name, const SelectionPtr &owner) {
    string canonical = name;
    if (owner && !owner->package->single_file) {
        const auto &pkg = *owner->package;
        if (name == pkg.module)
            throw VulException("E_CYCLE: Recursive component simulation instantiation of " + name);
        auto dep = pkg.dependencies.find(name);
        for (const auto &file : owner->implementation.private_modules) {
            if (file.stem() != name) continue;
            if (dep != pkg.dependencies.end()) throw VulException("E_SYMBOL: private module conflicts with dependency " + name);
            return {name,pkg.root / file,{},owner};
        }
        if (dep == pkg.dependencies.end())
            throw VulException("E_DEPENDENCY: Component simulation module not found in package: " + name +
                               " (required by " + pkg.module + ")");
        canonical = dep->second.module;
    }
    if (imports.candidates.contains(canonical)) {
        auto pkg = load(canonical);
        return {canonical,pkg->root / pkg->interface_file,pkg,{}};
    }
    if (lookup) {
        if (auto unit = lookup(canonical)) return {canonical, unit->source().file, {}, {}, {}, unit};
    }
    throw VulException("E_DEPENDENCY: Module file not found for module: " + canonical);
}

const VulArgumentExpressions &BuildSession::inputs(const Package &package) {
    // A session has at most one CLI target. Read its option alphabet once so
    // sibling bindings can compare symbolic values before specialization.
    if (!cli_inputs) {
        auto &bindings = cli_inputs.emplace(imports.bindings);
        if (std::any_of(bindings.begin(),bindings.end(),[](const auto &pair) {
                return pair.second.kind == VulArgumentExpression::Option;
            })) {
            for (auto &item : vulir::parameterSchema(publicUnit(package))) {
                if (auto it = bindings.find(item.name); it != bindings.end())
                    it->second.choices = std::move(item.options);
            }
        }
    }
    return *cli_inputs;
}

VulBindingContext BuildSession::context(const Source &src, const VulArguments &args, const SelectionPtr &scope) {
    VulBindingContext binding{project.global_configlib,project.global_bundlelib,args,
        [this,scope,prefix=src.override_path](const string &module, const string &path, const VulArguments &a) {
            VulErrorContextGuard guard("binding exports from " + path + " of " + module);
            auto child = resolve(module,scope);
            if (!prefix.empty()) {
                auto actual = prefix + "." + path;
                if (selector.ancestor(actual)) child.override_path = std::move(actual);
            }
            return parse(child,a,true).module.bindings;
        },nullptr,!src.package || src.package->single_file,src.identity(),&project.global_booleans};
    binding.trace = !imports.report.empty() || !lookup;
    if (binding.trace && (scope || src.package)) {
        // Give the public report stable paths even after temporary package
        // extraction and generator staging directories have been released.
        const auto &pkg = scope ? *scope->package : *src.package;
        const auto file = scope && src.package ? pkg.root / scope->implementation.source : src.file;
        if (!pkg.artifact_key.empty())
            trace_files[file.string()] = (pkg.outputPath() / file.lexically_relative(pkg.root)).generic_string();
        else if (pkg.origin.extension() == ".vulcomp")
            trace_files[file.string()] = pkg.origin.string() + "!/" + file.lexically_relative(pkg.root).generic_string();
    }
    if (!imports.test_component.empty() && !imports.bindings.empty() &&
        (selector.path.empty() || selector.parent == src.override_path)) {
        binding.override_indices = selector.path.empty() ? nullptr : &selector.indices;
        binding.overrides = [this,scope](const string &module, const string &name) -> const VulArgumentExpressions * {
            if (!selector.path.empty() && selector.leaf != name) return nullptr;
            // A private module can have the very same name as the requested
            // component. Conversely a dependency can be imported by alias.
            auto child = resolve(module,scope);
            return child.package && child.name == imports.test_component ? &inputs(*child.package) : nullptr;
        };
    }
    return binding;
}

const BuildSession::Draft &BuildSession::parse(const Source &src, const VulArguments &args, bool preview) {
    const bool interface_only = preview || (src.package && !src.package->single_file);
    ParseKey key{src.identity(),args,interface_only,src.override_path};
    if (auto found = drafts.find(key); found != drafts.end()) return found->second;
    if (std::find(stack.begin(), stack.end(), src.identity()) != stack.end()) {
        string path;
        for (const auto &name : stack) path += name + " -> ";
        throw VulException("E_CYCLE: export dependency " + path + src.identity());
    }
    stack.push_back(src.identity());
    auto binding = context(src,args,src.owner);
    auto read = [&](const fs::path &path) {
        auto input = src.unit ? *src.unit :
            src.package && interface_only ? publicUnit(*src.package, path) :
            packageUnit(src.name, path, interface_only ? FileRole::Preview : FileRole::Module,
                        interface_only ? nullptr : src.owner.get());
        return vulir::bindModule(input, project.global_names, binding, interface_only);
    };
    Draft draft{src.file, read(src.file)};
    if (src.package && src.package->dynamic_interface) {
        Instance initial{};
        instantiate(initial,draft.module);
        auto request = freeze(src,initial);
        request["schema"] = describeParameters(publicUnit(*src.package));
        draft.public_file = generators.describe(*src.package,request,project.component_extractions);
        const auto path = fs::path("interfaces") / src.name / (request.at("semantic_key").get<string>() + ".vul");
        if (binding.trace) trace_files[draft.public_file.string()] = path.generic_string();
        if (lookup && !target.release) project.component_debug_sources[draft.public_file.string()] = path;
        if (describeParameters(publicUnit(*src.package, draft.public_file)) != request.at("schema"))
            throw VulException("E_GENERATOR: describe must preserve the declared parameter schema");
        draft.module = read(draft.public_file);
    }
    if (src.package && src.package->legacy) {
        for (auto *rules : {&src.package->simulation,&src.package->rtl})
            for (auto &impl : *rules)
                for (auto &cond : impl.when)
                    if (!draft.module.bindings.parameters.contains(cond.parameter))
                        throw VulException("E_PROVIDER: Unknown component PARAMETER " + cond.parameter +
                                           " in condition for " + impl.source.string());
    }
    stack.pop_back();
    return drafts.emplace(std::move(key),std::move(draft)).first->second;
}

void BuildSession::instantiate(Instance &m, const VulBoundModule &module) {
    instantiateModule(m,module,project.global_configlib,project.global_bundlelib);
    bindChildAsyncFacts(m);
}

Json BuildSession::freeze(const Source &source, const Instance &m) {
    auto request = describeInterface(m,project.global_bundlelib,source.package.get());
    request["component"] = source.name;
    request["version"] = source.package ? source.package->version : "";
    request["semantic_key"] = digest(source.identity() + "\n" +
        (source.package ? source.package->closure_digest : "") + "\n" + request.dump());
    return request;
}

const BuildSession::Specialization &BuildSession::specialize(
    const Source &src, const Draft &draft, const VulArguments &args, Instance &m
) {
    auto &variants = memo[{src.identity(),args,false,src.override_path}];
    const auto facts = asyncKey(m);
    if (auto found = variants.find(facts); found != variants.end()) return *found->second;
    auto request = freeze(src,m);
    const string key = request["semantic_key"];
    if (!request["spec"]["incomplete"].empty())
        throw VulException("E_BIND: Unconnected child ASYNC port or Unbound ASYNC port: " +
                           request["spec"]["incomplete"].dump());
    // Equivalent public specs can still need different child wiring when
    // only one element of a replicated parent receives a test override.
    const string local_key = src.override_path.empty() ? key : key + "@" + src.override_path;
    if (auto found = definitions.find(local_key); found != definitions.end()) {
        variants[facts] = &found->second;
        return found->second;
    }
    auto definition = std::make_shared<Definition>();
    definition->spec = specs.emplace(key,SpecId{uint32_t(specs.size()+1)}).first->second;
    definition->id = {uint32_t(definitions.size()+1)};
    definition->origin = src.identity();
    definition->provider = "native";
    SelectionPtr selection = src.owner;
    shared_ptr<const VulBoundModule> body;
    if (src.package) {
        auto pkg = src.package;
        Json reasons;
        const auto *rule = &selectProvider(*pkg,target,request,m.concatInstancePath("::"),&reasons);
        definition->provider = rule->id;
        VulErrorContextGuard guard("provider " + src.name + "::" + rule->id + " from " + pkg->origin.string());
        validateImplementation(*pkg,*rule);
        if (rule->kind == "generator") {
            pkg = generators.generate(*pkg,*rule,request,target);
            rule = &(target.backend == "sim" ? pkg->simulation : pkg->rtl).front();
            const auto name = pkg->outputPath().filename().string();
            if (imports.candidates.contains(name))
                throw VulException("E_SYMBOL: artifact conflicts with component " + name);
            auto [entry,inserted] = project.components.emplace(name,pkg);
            if (!inserted && entry->second->artifact_key != pkg->artifact_key)
                throw VulException("E_SYMBOL: conflicting artifact directory " + name);
        }
        selection = std::make_shared<Selection>(pkg,*rule);
        used[pkg->outputPath().filename().string()].insert(rule);
        request["rules"] = std::move(reasons);
        if (rule->kind == "vul" && !pkg->single_file) {
            auto binding = context(src,args,selection);
            binding.frozen = &draft.module.bindings;
            VulErrorContextGuard checking("E_INTERFACE: checking " + draft.public_file.string());
            auto input = packageUnit(src.name, pkg->root / rule->source, FileRole::Implementation, selection.get());
            auto unit = vulir::bindModule(input, project.global_names, binding, false,
                                          publicUnit(*src.package, draft.public_file));
            body = std::make_shared<VulBoundModule>(std::move(unit));
        } else if (rule->kind == "sv" || rule->kind == "cpp_model") {
            definition->body = rule->kind == "sv" ? BodyKind::ExternalSV : BodyKind::CppModel;
            m.component = selection;
            for (const auto &[name,expr] : rule->parameters)
                definition->rtl_parameters[name] = providerValue(expr,target,request);
            bindExternal(m,*definition,request,vulir::parameterSchema(publicUnit(*src.package)));
        }
    }
    request["provider"] = definition->provider;
    request["kind"] = selection ? selection->implementation.kind : "vul";
    request["spec_id"] = definition->spec.value;
    request["definition_id"] = definition->id.value;
    auto &result = definitions.emplace(local_key,Specialization{definition,selection,body,std::move(request)}).first->second;
    variants[facts] = &result;
    descriptions.emplace(definition->id,&result);
    return result;
}

void BuildSession::expand(Instance &m, const VulArguments &args) {
    auto parent = m.parent.lock();
    auto src = resolve(m.module_name,parent ? parent->component : nullptr);
    bool selected = src.package && src.name == imports.test_component;
    if (!selector.path.empty()) {
        auto path = m.concatInstancePath(".");
        selected = selected && selector.path == path;
        if (!imports.bindings.empty() && selector.ancestor(path)) src.override_path = std::move(path);
    }
    for (; parent; parent = parent->parent.lock())
        if (parent->definition->origin == src.identity())
            throw VulException("E_CYCLE: recursive instantiation of " + src.name + " at " + m.concatInstancePath("::",true));
    // Reuse staticized arrays without sharing physical children or mutable
    // state. Ports inferred from the parent must still bind at each site.
    auto &draft = parse(src,args,false);
    bool reusable = m.inArray() && !m.clockBoundary() && draft.module.async_ports.empty();
    auto cached = prototypes.find(&draft);
    if (reusable && cached != prototypes.end()) {
        Instance copy = cached->second;
        copy.parent = std::move(m.parent);
        copy.instance_path = std::move(m.instance_path);
        copy.instance_decl_name = std::move(m.instance_decl_name);
        copy.instance_array_indices = std::move(m.instance_array_indices);
        m = std::move(copy);
    } else {
        bindInstance(src,draft,m,args);
        if (reusable) {
            auto &prototype = prototypes.emplace(&draft,m).first->second;
            prototype.parent.reset();
            prototype.instance_path.clear();
            prototype.instance_decl_name.clear();
            prototype.instance_array_indices.clear();
        }
    }
    ++count;
    if (selected) test_component_seen = true;
    if (!imports.report.empty()) {
        auto row = descriptions.at(m.definition->id)->description;
        row["path"] = m.concatInstancePath("::",true);
        row["sources"] = argumentSources(row,args);
        row["binding_trace"] = bindingTrace(row,m.bindings,args);
        if (!imports.test_component.empty()) row["selected"] = selected;
        if (src.package) {
            row["package_digest"] = src.package->digest;
            row["package_source"] = src.package->origin.string();
        }
        instances.push_back(std::move(row));
    }
}

void BuildSession::bindInstance(const Source &src, const Draft &draft, Instance &m, const VulArguments &args) {
    // The interface and implementation share a binding. The scratch instance
    // contains only the hierarchy facts needed for clock/async checking.
    Instance scratch{};
    bool separate = src.package && !src.package->single_file;
    if (separate) {
        scratch.parent = m.parent;
        scratch.instance_path = m.instance_path;
        scratch.instance_decl_name = m.instance_decl_name;
        scratch.instance_array_indices = m.instance_array_indices;
        scratch.clock_div = m.clock_div;
        scratch.clock_domain = m.clock_domain;
    }
    auto &port_view = separate ? scratch : m;
    instantiate(port_view,draft.module);
    auto &specialized = specialize(src,draft,args,port_view);
    auto &def = *specialized.definition;
    if (specialized.body) {
        VulErrorContextGuard guard("E_INTERFACE: checking " + def.provider + " against " + draft.public_file.string());
        instantiate(m,*specialized.body);
        // The implementation pass uses frozen values; only the declaration
        // pass observed the expression dependencies and the public locations.
        m.bindings.trace = draft.module.bindings.trace;
    } else if (separate) {
        scratch.clock_phase = m.clock_phase;
        m = std::move(scratch);
    }
    m.definition = specialized.definition;
    m.component = specialized.selection;
    if (def.body == BodyKind::CppModel)
        bindModel(m,def,specialized.description,vulir::parameterSchema(publicUnit(*src.package)));
    if (m.component) {
        const auto &model = *m.component;
        // Resolve relative data in the selected package, even if the unit
        // provider omitted all debug locations. Private modules have their
        // own source directories within that implementation.
        const auto module_source = src.owner ? src.file : model.package->root / model.implementation.source;
        for (auto &rom : m.roms) {
            if (!model.implementation.auto_discover)
                rom.init_path = model.resolveSimulationFile(module_source, rom.init_path).generic_string();
            model.package->simulationResourcePath(rom.init_path);
        }
    }
}

uint32_t BuildSession::elaborate(const shared_ptr<Instance> &top_instance, const VulArguments &top_args,
                                 const string &library) {
    struct InstanceToProcess {
        shared_ptr<VulStaticModuleInstance> ptr;
        VulArguments arguments;
    };
    std::deque<InstanceToProcess> todo_queue;

    todo_queue.push_back({top_instance, top_args});

    uint32_t instance_count = 0;
    while (!todo_queue.empty()) {
        auto [instance_ptr, arguments] = std::move(todo_queue.front());
        todo_queue.pop_front();
        auto parent = instance_ptr->parent.lock();
        auto loc = parent ? parent->declaration(instance_ptr->instance_decl_name) : VulDebugLoc{};
        VulErrorContextGuard _err{"parsing instance " + instance_ptr->concatInstancePath("::", true) +
            " of module " + instance_ptr->module_name + (loc.valid() ? " at " + loc.file + ":" + std::to_string(loc.line) : "")};
        expand(*instance_ptr,arguments);
        instance_ptr->instance_id = instance_count++;

        // Expand physical instances; their declaration paths still identify shared generated definitions.
        for (const auto& [child_name, decl] : instance_ptr->instances) {
            if (decl.array_dims.size() > 2) throw VulException("Only up to 2 child instance array dimensions are currently supported");
            vector<ConfigRealValue> coords;
            std::function<void(size_t)> expand = [&](size_t dim) {
                if (dim < decl.array_dims.size()) {
                    for (ConfigRealValue i = 0; i < decl.array_dims[dim]; ++i) {
                        coords.push_back(i); expand(dim + 1); coords.pop_back();
                    }
                    return;
                }
                auto child = std::make_shared<VulStaticModuleInstance>();
                child->instance_path = instance_ptr->instance_path;
                child->instance_path.push_back(concreteInstanceName(child_name, coords));
                child->instance_decl_name = child_name;
                child->clock_div = decl.clock_div;
                child->clock_phase = decl.clock_phase;
                child->clock_domain = decl.clock_domain;
                child->instance_array_indices = coords;
                child->module_name = decl.module_name;
                child->parent = instance_ptr;
                instance_ptr->children.push_back(child);
                if (decl.element_binding && decl.element_binding->coordinates == coords) {
                    todo_queue.push_back({child, decl.element_binding->arguments});
                } else {
                    auto overrides = decl.arguments;
                    for (const auto &[axis, name] : decl.coordinate_bindings)
                        overrides.values[name] = coords.at(axis);
                    todo_queue.push_back({child, std::move(overrides)});
                }
            };
            expand(0);
        }
    }
    if (!imports.test_component.empty() && !test_component_seen)
        throw VulException("E_BIND: test harness does not instantiate package " + imports.test_component +
                           (selector.path.empty() ? "" : " at " + selector.path));
    project.top_module_instance = top_instance;
    {
        VulErrorContextGuard guard("E_INTERFACE: checking concrete connections and module signatures");
        materializeConcreteConnections(top_instance);
        vulmodule::detail::lowerStagedPipelines(*top_instance, project.global_bundlelib, project.global_helper_codes, library);
        bindAsyncQueues(*top_instance, !lookup);
        planClocks(*top_instance);
        validateStaticProject(project);
    }
    collect();
    return instance_count;
}

void BuildSession::collect() {
    Json resolution = Json::object();
    for (const auto &[name,pkg] : project.components) {
        Json entry = {{"module",pkg->module},{"version",pkg->version},{"digest",pkg->digest},
                      {"closure",pkg->closure_digest}};
        const bool debug = lookup && !target.release;
        const bool archive = pkg->origin.extension() == ".vulcomp" && pkg->artifact_key.empty();
        auto preserve = [&](const fs::path &file) {
            project.component_debug_sources[(pkg->root / file).string()] = pkg->outputPath() / file;
        };
        if (debug && archive) {
            for (const auto &file : pkg->interface_headers) preserve(file);
            if (!pkg->dynamic_interface) preserve(pkg->interface_file);
        }
        if (auto used_it = used.find(name); used_it != used.end()) {
            if (debug && (archive || !pkg->artifact_key.empty())) {
                for (const auto *rule : used_it->second) {
                    if (rule->kind != "vul") continue;
                    preserve(rule->source);
                    for (const auto &file : rule->private_modules) preserve(file);
                }
            }
            auto files = pkg->selectedFiles(used_it->second);
            if (target.backend == "rtl") {
                std::erase_if(files.sources, [](const auto &path) { return path.extension() == ".cpp"; });
                std::erase_if(files.support, [](const auto &path) {
                    return path.extension() == ".h" || path.extension() == ".hpp";
                });
            }
            entry["sources"] = files.sources;
            entry["support"] = files.support;
            for (auto rule : used_it->second) entry["providers"][rule->id] = rule->source.string();
            project.used_components.emplace(name,std::move(files));
        }
        resolution[name] = std::move(entry);
    }
    if (!resolution.empty()) project.component_lock = resolution.dump();
    if (project.top_module_instance && std::any_of(definitions.begin(), definitions.end(), [](const auto &item) {
            const auto &def = *item.second.definition;
            return !def.calls.empty() || !def.combinational.empty();
        })) checkDependencies(*project.top_module_instance);
}

Json BuildSession::stats() const {
    return {{"describe_calls",generators.describe_calls},{"generate_calls",generators.generate_calls},
            {"cache_hits",generators.cache_hits},{"unique_specs",specs.size()},
            {"unique_artifacts",definitions.size()},{"instances",count}};
}

void BuildSession::finish() {
    // Harness attachment adds the "sim" segment to normalized class names.
    // Check external collisions against exactly the names used by the backend.
    if (target.backend == "rtl" && !used.empty()) checkExternalNames(project);
    generators.publish();
    if (!imports.report.empty()) {
        Json report = {{"stats",stats()},{"instances",std::move(instances)},
                       {"backend",target.backend},{"route",target.route},{"release",target.release}};
        if (!project.component_lock.empty()) report["resolution"] = Json::parse(project.component_lock);
        project.component_report = report.dump(2);
    }
}

Json BuildSession::inspect(const string &name, bool explain, bool materialize,
                           const fs::path &out, const std::function<void(const Instance &)> &validate) {
    auto src = resolve(name,{});
    auto args = vulgeneric::evaluateArguments(project, inputs(*src.package));
    auto m = std::make_shared<Instance>();
    m->instance_path = {name};
    m->module_name = name;
    Json result;
    if (materialize) {
        elaborate(m,args);
        if (target.backend == "rtl") checkExternalNames(project);
        if (validate) {
            std::set<DefinitionId> checked;
            auto visit = [&](auto &self, const Instance &node) -> void {
                if (checked.insert(node.definition->id).second) {
                    VulErrorContextGuard context("validating " + node.concatInstancePath("::"));
                    validate(node);
                }
                for (const auto &child : node.children) self(self,*child);
            };
            visit(visit,*m);
        }
        result = descriptions.at(m->definition->id)->description;
        if (!out.empty()) {
            imports.validateOutputPath(out);
            if (fs::exists(out) && (!fs::is_directory(out) || !fs::is_empty(out)))
                throw VulException("E_ARG: output is not empty: " + out.string());
            copyArtifact(*m->component->package,{&m->component->implementation},out);
            for (const auto &[pkg,files] : project.used_components) {
                const auto &dep = project.components.at(pkg);
                if (dep == m->component->package) continue;
                copyArtifact(*dep,used.at(pkg),out / dep->outputPath());
            }
        }
    } else {
        auto &draft = parse(src,args,true);
        instantiate(*m,draft.module);
        result = freeze(src,*m);
        if (result["spec"]["incomplete"].empty()) specs.emplace(result.at("semantic_key").get<string>(),SpecId{1});
        if (explain) {
            auto &rule = selectProvider(*src.package,target,result,name,&result["rules"]);
            result["provider"] = rule.id;
            result["kind"] = rule.kind;
        }
    }
    result["sources"] = argumentSources(result,args);
    result["binding_trace"] = bindingTrace(result,m->bindings,args);
    result["schema"] = describeParameters(publicUnit(*src.package));
    result["target"] = {{"backend",target.backend},{"route",target.route},{"release",target.release},
                        {"vendor",target.vendor},{"family",target.family}};
    result["complete"] = result["spec"]["incomplete"].empty();
    if (result["complete"].get<bool>()) result["pins"] = svPins(result["spec"]);
    result["stats"] = stats();
    for (auto &[id,pkg] : project.components)
        result["resolution"][id] = {{"version",pkg->version},{"digest",pkg->digest}};
    generators.publish();
    if (!imports.report.empty()) writeJson(imports.report,result);
    return result;
}
} // namespace vulcomponent
