#include "vulir/staticizer.hpp"
#include "vulir/capture_checks.hpp"
#include "vulir/static/capture_bridge.hpp"
#include "vulir/static/internal.hpp"

namespace vulir {
StaticSnapshot captureStatic(Revision input, BuildOptions options) try {
    options.archive = nullptr;
    detail::CaptureChecks checks(input, options);
    std::map<string, UnitBundle> children;
    auto analysis = checks.analyze(children);
    const auto &project = analysis.project;
    const auto &target = *analysis.target;
    const bool sim = target.backend == "sim";
    options.test_driver |= sim || (!target.release && project.sim_top);
    if (!sim) validateRtlDriver(project, options);

    auto [manifest, blobs] = statics::captureRecords(project, options, target);
    auto snapshot = statics::SnapshotBuilder::candidate(std::move(manifest), std::move(blobs));
    try {
        checks.verify(project);
    } catch (const std::exception &error) {
        raiseDiagnostic(diagnose(input.design.document, error, ErrorCode::IR_STALE));
    }
    return snapshot;
} catch (const std::filesystem::filesystem_error &error) {
    raiseDiagnostic(failure(ErrorCode::IR_IO, error.what()));
} catch (const std::exception &error) {
    raiseDiagnostic(diagnose(input.design.document, error, ErrorCode::IR_GENERATION));
}
} // namespace vulir
