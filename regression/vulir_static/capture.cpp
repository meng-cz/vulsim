// External client of vul_staticizer. The host removes all inputs between saves.
#include "vulir/staticizer.hpp"
#include "vulir/draft.hpp"
#include "module/instance.hpp"
#include "vulir/static/names.hpp"
#include <fstream>
#include <iostream>
#include <sstream>

// A middle-only host cannot link backend renderers. Their old member
// declarations must not appear even when the concrete model is included.
template<class T>
concept HasEmissionMembers = requires { &T::simDeclPath; } || requires { &T::simImplPath; } ||
    requires { &T::simClassName; } || requires { &T::simConcreteClassName; } ||
    requires { &T::definitionSuffix; } || requires { &T::rtlConcreteClassName; } ||
    requires { &T::rtlSvPath; } || requires { &T::rtlConcreteHlsPath; } ||
    requires { &T::rtlConcreteSvPath; } || requires { &T::testConstants; };
static_assert(!HasEmissionMembers<VulStaticModuleInstance>);
static_assert(!HasEmissionMembers<VulClockPlan>);

int main(int argc, char **argv) try {
    using namespace vulir;
    if (argc != 5) return 2;
    VulStaticModuleInstance instance;
    instance.module_name = "Lane";
    instance.instance_path = {"lane"};
    if (instance.definitionBase() != "Lane_lane" ||
        statics::variantName(instance.definitionBase(), 2) != "Lane_lane__v2" ||
        statics::simDeclPath(instance.normalizedInstancePath()) != "lane.decl.hpp") return 8;
    std::ostringstream bytes;
    bytes << std::ifstream(argv[1], std::ios::binary).rdbuf();
    auto draft = decodeDraft(bytes.str());
    if (!draft.ok()) raiseDiagnostic(draft.status);
    Project project;
    auto changed = project.execute(ReplaceDesign{Design{std::move(*draft.value)}});
    if (!changed.ok()) raiseDiagnostic(changed.status);
    std::ostringstream events;
    BuildOptions options;
    options.events = &events;
    options.library = argv[2];
    auto snapshot = captureStatic(project.readRevision(), options);
    auto log = events.str();
    if (log.find("Total instances:") == string::npos ||
        log.find("Total instances:") != log.rfind("Total instances:")) return 3;
    if (snapshot.target().backend != "sim" || snapshot.project().instances().size() != 3 ||
        snapshot.blobs().empty()) return 4;
    saveStatic(snapshot, argv[3]);
    auto loaded = loadStatic(argv[3]);
    if (loaded.id() != snapshot.id()) return 5;
    std::cout << "captured " << loaded.id() << std::endl;
    if (std::cin.get() != '\n') return 6;
    saveStatic(loaded, argv[4]);
    if (loadStatic(argv[4]).id() != snapshot.id()) return 7;
    std::cout << "resaved " << loaded.id() << std::endl;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
