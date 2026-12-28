#include "vulir/static.hpp"

namespace vulir {
ProjectStatus emitStatic(const StaticSnapshot &snapshot, ArtifactSink &sink, const StaticHost &host) {
    return snapshot.target().backend == "sim" ? emitStaticSim(snapshot, sink, host)
                                              : emitStaticRtl(snapshot, sink, host);
}
} // namespace vulir
