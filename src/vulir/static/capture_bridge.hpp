#pragma once

#include "bridge.hpp"
#include "capture_definitions.hpp"
#include "vulir/project.hpp"

namespace vulir::statics {
struct Records {
    Json manifest;
    Blobs blobs;
};

Nodes preorder(const VulConcreteProject &);
Records captureRecords(const VulStaticProject &, const BuildOptions &, const vulcomponent::BuildTarget &,
                       const PipelineTimingConfig *hostTiming = nullptr);
void captureDefinitions(Json &, const VulStaticProject &, const Nodes &);
void captureTree(Json &, const VulStaticProject &, const Nodes &);
void captureInputs(Json &, Blobs &, const VulStaticProject &, const BuildOptions &, const Nodes &,
                   const PipelineTimingConfig *hostTiming);
} // namespace vulir::statics
