#include "emission.hpp"
#include "bridge.hpp"
#include "internal.hpp"

#include <llvm/Config/llvm-config.h>

namespace vulir::statics {
namespace fs = std::filesystem;

Emission assemble(const StaticProject &model, const Blobs &blobs, const StaticHost &host) {
    const auto &target = model.target();
    if (target.at("llvm") != LLVM_VERSION_STRING)
        raiseDiagnostic(failure(ErrorCode::IR_VERSION, "Expected LLVM " LLVM_VERSION_STRING, "/target/llvm"));

    Emission result;
    result.work = temporaryDirectory(host.temporaryDirectory.empty() ? fs::temp_directory_path() : host.temporaryDirectory);
    auto &options = result.options;
    options.library = (*result.work / "vullib").string();
    options.circt = target.at("route") == "circt";
    options.release = target.at("release");
    options.test_driver = model.driver() != nullptr;
    options.journal = target.at("journal");
    if (target.at("route") == "sim") target.at("program").get_to(options.program);
    options.events = host.events;

    Nodes nodes(model.instances().size());
    for (size_t i = 0; i < nodes.size(); ++i) {
        nodes[i] = std::make_shared<VulStaticModuleInstance>();
        nodes[i]->instance_id = i;
    }
    assembleDefinitions(model, result.project, nodes);
    assembleTree(model, result.project, nodes);
    assembleInputs(model, blobs, result.project, nodes, *result.work);
    return result;
}

ProjectStatus replay(const StaticSnapshot &snapshot, ArtifactSink &sink, const StaticHost &host,
                     bool sim, Emitter emit) {
    ProjectStatus result;
    result.state = ProjectState::Valid;
    result.target = snapshot.target();
    try {
        if ((snapshot.target().backend == "sim") != sim)
            raiseDiagnostic(failure(ErrorCode::IR_BIND, "Snapshot backend mismatch", "/target/route"));
        if (const auto dest = sink.destination(); !dest.empty()) outputDirectory(dest);
        const auto input = assemble(snapshot.project(), snapshot.blobs(), host);
        return deliver(result, input, emit, sink);
    } catch (const fs::filesystem_error &error) {
        result.status = failure(ErrorCode::IR_IO, error.what());
    } catch (const std::exception &error) {
        result.status = diagnose({}, error, ErrorCode::IR_GENERATION);
    }
    return result;
}
} // namespace vulir::statics
