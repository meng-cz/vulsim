// A standalone reader linked with just vulstatic_reader and its dependencies.
#include "vulir/static/reader.hpp"
#include "vulir/diagnostic.hpp"
#include <iostream>

int main(int argc, char **argv) try {
    if (argc != 2 && argc != 3) return 2;
    const auto package = vulir::loadStatic(argv[1]);
    const auto &model = package.project();
    const auto top = model.instances().row(model.top());
    const auto definition = model.definitions().row(top.definition());
    const auto clock = model.clocks().row(top.clock());
    if (!clock.source()) (void)model.clocks().row(clock.parent());
    for (uint32_t i = 0; i < model.files().size(); ++i) {
        auto file = model.files().row({i});
        if (!package.blobs().contains(file.digest())) return 3;
    }
    if (argc == 3) vulir::saveStatic(package,argv[2]);
    std::cout << package.id() << ' ' << package.target().backend << ' ' << definition.module()
              << ' ' << model.instances().size() << ' ' << model.files().size() << '\n';
    return 0;
} catch (const std::exception &error) {
    auto status = vulir::diagnose({},error);
    std::cerr << status.name() << " at " << status.path << ": " << status.message << '\n';
    return 1;
}
