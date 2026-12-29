// The caller can be inside a static adapter whose public API exposes no VUL types.
#include "vulir/project.hpp"
#include <iostream>

int assessProject(bool sim, bool rtl) {
    using namespace vulir;
    Project project;
    AddUnit top{{"module", "m", "Counter"}};
    AddNode width{"m", {"parameter", "w", {{"name", "WIDTH"}, {"default", "8"}}}};
    Node run{"simulation", "run"};
    run.body = Code{"sim_reset();"};
    AddUnit harness{{"harness", "bench", "", {run}}};
    SelectTop select{"Counter"};
    if (!project.applyBatch(0, {&top, &width, &harness, &select}).ok()) return 1;
    const auto editable = project.assess(ProjectState::Editable);
    if (!editable.ok() || editable.state != ProjectState::Editable) return 2;
    const auto valid = project.assess(ProjectState::Valid, BuildOptions{});
    if (!valid.ok() || valid.state != ProjectState::Valid) {
        std::cerr << valid.status.message << '\n';
        return 3;
    }
    auto check = [](const ProjectStatus &result, bool available, const string &backend) {
        if (available) {
            if (result.ok() && result.state == ProjectState::Buildable &&
                result.target && result.target->backend == backend) return true;
        } else if (result.status.code == ErrorCode::IR_UNSUPPORTED && result.state == ProjectState::Editable)
            return true;
        std::cerr << backend << " expected available=" << available << ", got "
                  << result.status.name() << " " << result.status.message << '\n';
        return false;
    };
    const auto hardware = project.assess(ProjectState::Buildable);
    if (!check(hardware, rtl, "rtl")) return 4;
    BuildOptions options;
    options.entry = Entry{"Counter", "bench"};
    if (!check(project.assess(ProjectState::Buildable, options), sim, "sim")) return 5;
    std::cout << "Editable Valid " << hardware.status.name() << '\n';
    return 0;
}

#ifndef ASSESS_ADAPTER
int main() { return assessProject(false, false); }
#endif
