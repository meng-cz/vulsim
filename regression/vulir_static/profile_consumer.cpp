// External client of exactly one offline backend, with no Core headers.
#include "vulir/static.hpp"
#include <iostream>

int main(int argc, char **argv) try {
    if (argc != 3) return 2;
    const auto snapshot = vulir::loadStatic(argv[1]);
    vulir::DirectorySink output(argv[2]);
#if defined(STATIC_SIM)
    const auto result = vulir::emitStaticSim(snapshot, output);
#elif defined(STATIC_RTL)
    const auto result = vulir::emitStaticRtl(snapshot, output);
#endif
    if (result.ok() && result.state == vulir::ProjectState::Buildable) {
        std::cout << snapshot.id() << '\n';
        return 0;
    }
    std::cerr << result.status.name() << " at " << result.status.path << ": " << result.status.message << '\n';
    return 1;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 2;
}
