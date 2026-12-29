#include "assess.hpp"

namespace vulir::detail {
#ifdef VULIR_LINK_RTL
constinit const AssessGenerator assessRtl = &Project::rtlgen;
#else
constinit const AssessGenerator assessRtl = nullptr;
#endif
} // namespace vulir::detail
