#include "assess.hpp"

namespace vulir::detail {
#ifdef VULIR_LINK_SIM
constinit const AssessGenerator assessSim = &Project::simgen;
#else
constinit const AssessGenerator assessSim = nullptr;
#endif
} // namespace vulir::detail
