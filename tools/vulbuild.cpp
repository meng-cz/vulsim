#include "build_host.hpp"
#include <iostream>

namespace {
using std::string;
constexpr auto usage =
    "Usage: vulbuild --ir FILE --backend sim|rtl|circt [--emit-static] -o OUT [-c FILE] [-C DIR] [--asset SLOT=PATH] [--header NAME=FILE]\n"
    "       vulbuild --snapshot DIR -o OUT\n"
    "       vulbuild --static DIR -o OUT\n"
    "Use --emit-static to freeze the selected target and --static to generate from it.\n"
    "Draft options: --unit-binding FILE, --trust DIR|DIGEST, --cache DIR, --vullib DIR, --config-dir DIR.\n"
    "With --unit-binding all package units must be preconverted. Imports, bindings and --trust may repeat.\n"
    "OUT must be new or empty.\n";
}

int main(int argc, char **argv) try {
    if (argc == 2 && (string(argv[1]) == "--help" || string(argv[1]) == "-h")) {
        std::cout << usage;
        return 0;
    }
    auto command = vulhost::parseCommand(argc, argv, true);
    if (!command.staticInput.empty()) vulhost::buildStatic(command.staticInput, command.out);
    else if (!command.snapshot.empty()) vulhost::replay(command.snapshot, command.out);
    else {
        vulhost::Session session(command.input);
        if (command.emitStatic) session.exportStatic(command.backend, command.out);
        else session.generate(command.backend, command.out);
    }
    return 0;
} catch (const std::invalid_argument &error) {
    std::cerr << "vulbuild: " << error.what() << '\n' << usage;
    return 2;
} catch (const std::exception &error) {
    std::cerr << "vulbuild: " << error.what() << '\n';
    return 1;
}
