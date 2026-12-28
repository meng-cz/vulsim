#include "capture_bridge.hpp"
#include "internal.hpp"
#include "vulir/static_capture.hpp"
#include "vulir/capture_checks.hpp"

namespace vulir {
namespace fs = std::filesystem;
namespace {
void capture(const Revision &input, BuildOptions &options, const fs::path &root) {
    options.archive = nullptr;
    detail::CaptureChecks checks(input,options);
    std::map<string,UnitBundle> children;
    auto analysis = checks.analyze(children);
    const auto &project = analysis.project;
    const auto &target = *analysis.target;
    const bool sim = target.backend == "sim";
    options.test_driver = sim || options.test_driver || (!target.release && project.sim_top);
    if (!sim) validateRtlDriver(project,options);

    auto [manifest, blobs] = statics::captureRecords(project, options, target);
    try {
        checks.verify(project);
    } catch (const std::exception &error) {
        raiseDiagnostic(failure(ErrorCode::IR_STALE,error.what()));
    }
    manifest["snapshotId"] = statics::digest(manifest.dump());
    statics::writePackage(root,manifest.dump(),blobs);
}
} // namespace

StaticSnapshot freezeStatic(Revision input) {
    return freezeStatic(std::move(input), {});
}

StaticSnapshot freezeStatic(Revision input, BuildOptions options) try {
    const auto stage = statics::temporaryDirectory(fs::temp_directory_path());
    capture(input,options,*stage/"candidate");
    // The analysis and its mutable tree are gone. Only a round-tripped,
    // independently generated candidate can escape to the caller.
    auto snapshot = loadStatic(*stage/"candidate");
    DirectorySink trial(*stage/"trial");
    const auto result = emitStatic(snapshot,trial);
    if (!result.ok()) raiseDiagnostic(result.status);
    return snapshot;
} catch (const fs::filesystem_error &error) {
    raiseDiagnostic(failure(ErrorCode::IR_IO,error.what()));
} catch (const std::exception &error) {
    raiseDiagnostic(diagnose(input.design.document,error,ErrorCode::IR_GENERATION));
}
} // namespace vulir
