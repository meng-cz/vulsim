#include "vulir/operations.hpp"
#include "vulir/draft.hpp"

int main() {
    using namespace vulir;
    if (describeKinds().size()!=61 || describeOperations().size()!=80) return 4;
    for (auto capability : describeCapabilities()) {
        if (capability.name=="synthesis" && capability.implemented) return 5;
        if (capability.name!="model" && capability.available) return 6;
    }
    Project project;
    AddUnit top{{"module","m","Counter"}};
    AddNode width{"m",{"parameter","w",{{"name","WIDTH"},{"default","8"}}}};
    SelectTop select{"Counter"};
    if (!project.applyBatch(0,{&top,&width,&select}).ok()) return 1;
    auto bytes = encodeDraft(project.document());
    if (!bytes.ok() || !decodeDraft(*bytes.value).ok()) return 7;
    const auto version = project.readRevision();
    if (!project.undo().ok() || !project.document().units.empty()) return 2;
    if (!project.redo().ok() || project.revision() != 3) return 3;
    return version.design.document.units.at(0).decls.at(0).attrs.at("default") != "8";
}
