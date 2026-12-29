#include "storage.hpp"
#include "vulir/static_capture.hpp"
#include "vulir/staticizer.hpp"

namespace vulir {
namespace fs = std::filesystem;

StaticSnapshot freezeStatic(Revision input) {
    return freezeStatic(std::move(input), {});
}

StaticSnapshot freezeStatic(Revision input, BuildOptions options) try {
    const auto stage = statics::temporaryDirectory(fs::temp_directory_path());
    const auto path = *stage / "candidate";
    string id;
    {
        const auto candidate = captureStatic(std::move(input), std::move(options));
        id = candidate.id();
        saveStatic(candidate, path);
    }

    // Only the round-tripped bytes are used for the trial and publication.
    auto snapshot = loadStatic(path);
    if (snapshot.id() != id)
        raiseDiagnostic(failure(ErrorCode::IR_ID, "Candidate changed during publication", "/snapshotId"));
    DirectorySink trial(*stage / "trial");
    const auto result = emitStatic(snapshot, trial);
    if (!result.ok()) raiseDiagnostic(result.status);
    return snapshot;
} catch (const fs::filesystem_error &error) {
    raiseDiagnostic(failure(ErrorCode::IR_IO, error.what()));
} catch (const std::exception &error) {
    raiseDiagnostic(diagnose({}, error, ErrorCode::IR_GENERATION));
}
} // namespace vulir
