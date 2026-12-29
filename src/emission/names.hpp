#pragma once

#include <string>

struct VulStaticModuleInstance;

namespace emission {
std::string concreteClassName(const VulStaticModuleInstance &module);
std::string simDeclPath(const VulStaticModuleInstance &module);
std::string simImplPath(const VulStaticModuleInstance &module);
std::string rtlSvPath(const VulStaticModuleInstance &module);
std::string rtlConcreteHlsPath(const VulStaticModuleInstance &module);
std::string rtlConcreteSvPath(const VulStaticModuleInstance &module);
} // namespace emission
