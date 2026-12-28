#include "capture_bridge.hpp"
#include <llvm/Config/llvm-config.h>

namespace vulir::statics {
Records captureRecords(const VulStaticProject &project, const BuildOptions &options,
                       const vulcomponent::BuildTarget &target, const PipelineTimingConfig *hostTiming) {
    const bool sim = target.backend == "sim";
    if (!project.top_module_instance)
        raiseDiagnostic(failure(ErrorCode::IR_ENTRY, "Generation requires a top module", "/entry/top"));
    if (options.test_driver && !project.sim_top)
        raiseDiagnostic(failure(ErrorCode::IR_ENTRY, "Driver requires a test harness", "/entry/harness"));
    const auto nodes = preorder(project);
    const auto &path = nodes.front()->instance_path;
    Json selected{{"route",sim ? "sim" : target.route == "circt" ? "circt" : "rtl"},
                  {"vendor",target.vendor},{"family",target.family},{"release",target.release},
                  {"rootPath",path.size() == 1 ? "top" : "sim/top"},{"journal",options.journal},
                  {"dialect","vulcpp-0.1"},{"emitterABI",1},{"llvm",LLVM_VERSION_STRING}};
    if (sim) selected["program"] = options.program;
    else selected["rtlzzABI"] = 1;
    Json manifest{{"format","VULIR-Static"},{"version",1},{"target",std::move(selected)},
                  {"top","I0"},{"instances",Json(nodes.size(),Json::object())}};
    if (options.test_driver) manifest["driver"] = Json::object();

    Blobs blobs;
    captureDefinitions(manifest, project, nodes);
    captureInputs(manifest, blobs, project, options, nodes, hostTiming);
    // The variant key includes actual asset paths and local evaluation order.
    captureTree(manifest, project, nodes);
    return {std::move(manifest), std::move(blobs)};
}
} // namespace vulir::statics
