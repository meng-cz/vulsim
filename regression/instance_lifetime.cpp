// Exercise successful parsing and an interrupted expansion in one process.
#include "emission/names.hpp"
#include "elaboration/session.hpp"
#include "vcpp.hpp"

#include <iostream>
#include <stdexcept>

using Instance = VulStaticModuleInstance;
using WeakInstance = std::weak_ptr<Instance>;
namespace fs = std::filesystem;

static void check(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}

static void successfulParse(const fs::path &dir, bool simulation) {
    WeakInstance root, main, top, child;
    {
        auto project = simulation
            ? parseVcppStaticProject("", "", (dir / "Main.utb").string())
            : parseVcppStaticProject("", (dir / "Top.vul").string(), "", {}, VulComponentBackend::RTL);
        const auto &dut = project.top_module_instance;
        top = dut;
        check(dut && !dut->children.empty(), "missing array instances");
        child = dut->children.back();
        for (const auto &node : dut->children)
            check(node->parent.lock() == dut, "wrong parent on array element");
        auto &lane = *dut->children.back();
        lane.definition_variant = 2;
        if (simulation) {
            const auto &sim = project.sim_top;
            check(sim && sim->children.size() == 2 && dut->parent.lock() == sim, "missing simulation root");
            root = sim;
            main = sim->children.front();
            check(main.lock()->parent.lock() == sim && sim->children.back() == dut, "bad harness links");
            check(emission::simDeclPath(*dut) == "sim/top.decl.hpp", "wrong simulation hierarchy");
            check(emission::concreteClassName(lane) == "PE_sim_top_mesh__v2" &&
                  emission::simDeclPath(lane) == "sim/top/mesh.decl.hpp" &&
                  emission::simImplPath(lane) == "sim/top/mesh.impl.hpp", "wrong shared array headers");
        } else {
            check(!project.sim_top && dut->parent.expired(), "unexpected RTL harness");
            check(emission::concreteClassName(lane) == "PE_top_mesh__v2" &&
                  emission::rtlConcreteHlsPath(lane) == "top/mesh__v2.logic.cpp" &&
                  emission::rtlConcreteSvPath(lane) == "top/mesh__v2.sv", "wrong RTL variant paths");
        }
    }
    check(root.expired() && main.expired() && top.expired() && child.expired(), "retained instance tree");
}

static void interruptedExpansion(const fs::path &dir) {
    WeakInstance top, child;
    {
        VulStaticProject project;
        vulcomponent::Imports imports;
        parseProjectHeaders(project, {dir / "header.uh"}, {});
        // Hide the PE file so the lookup fails after child creation.
        auto design = vulcpp::readPackage("Top", dir / "Top.vul", vulir::FileRole::Module);
        vulcomponent::BuildSession session(project, imports, VulComponentBackend::Simulation,
            [&](const string &name) -> std::optional<vulir::UnitView> {
                if (name == "Top") return vulir::UnitView{design.document.units.front(), design.environment};
                return {};
            });
        auto dut = std::make_shared<Instance>();
        dut->module_name = "Top";
        dut->instance_path = {"top"};
        top = dut;
        try {
            session.elaborate(dut, {});
            throw std::runtime_error("missing PE was accepted");
        } catch (const VulException &error) {
            check(error.getError().msg.find("E_DEPENDENCY") != string::npos && !dut->children.empty(),
                  "failure did not exercise a partial hierarchy");
            child = dut->children.front();
        }
    }
    check(top.expired() && child.expired(), "retained partial hierarchy");
}

int main(int argc, char **argv) try {
    check(argc == 2, "expected path to regression/array");
    const auto dir = fs::canonical(argv[1]);
    for (int i = 0; i < 12; ++i) {
        successfulParse(dir, true);
        successfulParse(dir, false);
        interruptedExpansion(dir);
    }
    std::cout << "Instance lifetime checks passed\n";
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
