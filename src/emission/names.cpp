#include "names.hpp"
#include "module/instance.hpp"
#include "vulir/static/names.hpp"

namespace emission {
namespace names = vulir::statics;

string concreteClassName(const VulStaticModuleInstance &module) {
    return names::variantName(module.definitionBase(), module.definition_variant);
}

string simDeclPath(const VulStaticModuleInstance &module) {
    return names::simDeclPath(module.normalizedInstancePath());
}

string simImplPath(const VulStaticModuleInstance &module) {
    return names::simImplPath(module.normalizedInstancePath());
}

string rtlSvPath(const VulStaticModuleInstance &module) {
    return names::generatedPath(module.normalizedInstancePath()) + ".sv";
}

static string concretePath(const VulStaticModuleInstance &module) {
    return names::variantName(names::generatedPath(module.normalizedInstancePath()), module.definition_variant);
}

string rtlConcreteHlsPath(const VulStaticModuleInstance &module) {
    return concretePath(module) + ".logic.cpp";
}

string rtlConcreteSvPath(const VulStaticModuleInstance &module) {
    return concretePath(module) + ".sv";
}
} // namespace emission
