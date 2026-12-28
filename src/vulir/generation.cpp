#include "generation.hpp"
#include "instance_graph.h"
#include "capture_checks.hpp"
#include "static/capture_bridge.hpp"
#include "static/codec.hpp"

namespace vulir::detail {
namespace {
// Source locations belong to the live producer. They do not participate in
// definition equivalence or require the published package to name local files.
void attachDebug(const VulStaticModuleInstance &from, VulStaticModuleInstance &to) {
    to.declaration_locs = from.declaration_locs;
    to.helper_codes_debug = from.helper_codes_debug;
    auto blocks = [](const auto &source, auto &result) {
        for (auto &[name, block] : result) {
            const auto &old = source.at(name);
            block.codelines_debug = old.codelines_debug;
            block.cond_codelines_debug = old.cond_codelines_debug;
        }
    };
    blocks(from.serv_logic_blocks, to.serv_logic_blocks);
    blocks(from.query_logic_blocks, to.query_logic_blocks);
    for (size_t i = 0; i < to.tick_blocks.size(); ++i) {
        to.tick_blocks[i].declaration_loc = from.tick_blocks.at(i).declaration_loc;
        to.tick_blocks[i].codelines_debug = from.tick_blocks.at(i).codelines_debug;
    }
    for (size_t i = 0; i < to.registers.size(); ++i) {
        to.registers[i].declaration_loc = from.registers.at(i).declaration_loc;
        to.registers[i].reset_codelines_debug = from.registers.at(i).reset_codelines_debug;
    }
    for (size_t i = 0; i < to.wires.size(); ++i)
        to.wires[i].reset_codelines_debug = from.wires.at(i).reset_codelines_debug;
    for (size_t i = 0; i < to.pipelines.size(); ++i) {
        const auto &old = from.pipelines.at(i);
        auto &pipe = to.pipelines[i];
        pipe.declaration_loc = old.declaration_loc;
        pipe.codelines_debug = old.codelines_debug;
        for (size_t j = 0; j < pipe.calls.size(); ++j)
            pipe.calls[j].location = old.calls.at(j).location;
    }
    // A whole-array edge expands to one static edge for every source slot.
    size_t edge = 0;
    const ConcreteChildIndex children(from);
    for (const auto &old : from.concrete_connections) {
        const auto &ports = old.req_instance.empty() ? from.services : children.at(old.req_instance)->requests;
        const auto count = old.req_port_index < 0 ? ports.at(old.req_name).array_size : 1;
        for (size_t i = 0; i < count; ++i)
            to.concrete_connections.at(edge++).source_loc = old.source_loc;
    }
}

void attachDebug(const VulStaticProject &from, VulEmissionProject &to) {
    for (const auto &[file, logical] : from.component_debug_paths) {
        auto &resource = to.component_debug_sources[file];
        resource.output = logical.generic_string();
        resource.bytes = CaptureChecks::read(file);
    }
    to.global_helper_debug = from.global_helper_debug;
    to.test_harness.test_codelines_debug = from.test_harness.test_codelines_debug;
    to.test_harness.globalCodes_debug = from.test_harness.globalCodes_debug;
    for (auto &[name, service] : to.test_harness.services)
        service.cond_debug = from.test_harness.services.at(name).cond_debug;
    const auto old = statics::preorder(from);
    const auto nodes = statics::preorder(to);
    for (size_t i = 0; i < nodes.size(); ++i) attachDebug(*old.at(i), *nodes[i]);
}

ProjectStatus generateInto(const Analysis &built, const BuildOptions &options, statics::Emitter emit,
                           ArtifactSink &sink, const Document &document = {}) {
    ProjectStatus result = built;
    if (!built.ok()) return result;
    try {
        // In-process hosts may have other threads. Only the CLI coordinator
        // may fork parallel RTL workers.
        auto opts = options;
        if (!opts.processes) throw VulException("Expected positive process count");
        opts.processes = 1;
        opts.test_driver |= opts.backend == VulComponentBackend::Simulation || (built.project.sim_top && !opts.release);
        const auto input = prepare(built.project, opts, *built.target);
        return statics::deliver(built, input, emit, sink, document);
    } catch (const std::filesystem::filesystem_error &error) {
        result.status = failure(ErrorCode::IR_IO, error.what());
    } catch (const std::exception &error) {
        result.status = diagnose(document, error, ErrorCode::IR_GENERATION);
    }
    return result;
}

statics::Emission prepareInputs(const VulStaticProject &source, const BuildOptions &options,
                                const vulcomponent::BuildTarget &target, const PipelineTimingConfig *hostTiming) {
    auto [manifest, blobs] = statics::captureRecords(source, options, target, hostTiming);
    const auto model = statics::decodeProject(std::move(manifest));
    auto input = statics::assemble(model, blobs, {{}, options.events});
    input.options.processes = options.processes;
    attachDebug(source, input.project);
    return input;
}
} // namespace

statics::Emission prepare(const VulStaticProject &source, const BuildOptions &options,
                          const vulcomponent::BuildTarget &target) {
    return prepareInputs(source, options, target, nullptr);
}

statics::Emission prepareDirect(const VulStaticProject &source, const EmitOptions &options,
                               const PipelineTimingConfig *hostTiming) {
    BuildOptions build;
    static_cast<EmitOptions &>(build) = options;
    vulcomponent::BuildTarget target;
    if (hostTiming) {
        target.backend = "rtl";
        target.route = options.circt ? "circt" : "native";
    } else {
        build.test_driver = true;
    }
    target.release = options.release;
    return prepareInputs(source, build, target, hostTiming);
}

GeneratedFiles generate(const Project &input, BuildOptions options, VulComponentBackend backend, statics::Emitter emit) {
    options.backend = backend;
    const auto built = input.analyze(options);
    MemorySink memory;
    auto result = generateInto(built, options, emit, memory, input.document());
    if (!result.ok()) return {std::move(result)};
    return std::move(memory.output);
}

ProjectStatus reuse(const Analysis &built, const BuildOptions &options, VulComponentBackend backend,
                    statics::Emitter emit, ArtifactSink &sink) {
    if (backend != options.backend) {
        ProjectStatus result = built;
        result.status = failure(ErrorCode::IR_BIND, "Snapshot backend mismatch, capture again");
        return result;
    }
    return generateInto(built, options, emit, sink);
}
} // namespace vulir::detail
