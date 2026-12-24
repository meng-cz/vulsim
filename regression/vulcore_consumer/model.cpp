#include "vulir/operations.hpp"

int main() {
    using namespace vulir;
    Project project;
    AddUnit top{{"module","m","Counter"}};
    AddNode width{"m",{"parameter","w",{{"name","WIDTH"},{"default","8"}}}};
    SelectTop select{"Counter"};
    if (!project.applyBatch(0,{&top,&width,&select}).ok()) return 1;
    const auto version = project.readRevision();
    if (!project.undo().ok() || !project.document().units.empty()) return 2;
    if (!project.redo().ok() || project.revision() != 3) return 3;
    return version.design.document.units.at(0).decls.at(0).attrs.at("default") != "8";
}
