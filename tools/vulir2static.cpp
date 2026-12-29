#include "draft_host.hpp"
#include "vulir/staticizer.hpp"
#include <iostream>

namespace {
constexpr auto usage =
    "Usage: vulir2static --ir FILE --backend sim|rtl|circt -o DIR [options]\n"
    "Capture a Valid Static candidate from a project Draft, without running a backend.\n"
    "  -c/--component PATH, -C/--component-lib DIR  Import a package or library\n"
    "  --unit-binding FILE                          Preconverted package unit\n"
    "  --export-missing-unit DIR                    Write request.json and unit.vul or unit.uh\n"
    "                                               to a new DIR on a missing binding.\n"
    "                                               Still exits nonzero (IR_PROVIDER).\n"
    "  --asset SLOT=PATH, --header NAME=FILE        Bind a ROM or private driver header\n"
    "  --trust DIR|DIGEST                           Authorize a reviewed generator\n"
    "  --cache DIR                                  Generator cache\n"
    "  --vullib DIR, --config-dir DIR               Override adjacent vullib/ and config/\n"
    "Imports, bindings and --trust may repeat. -o/--out must be new or empty.\n";
}

int main(int argc, char **argv) try {
    if (argc == 2 && (std::string_view(argv[1]) == "--help" || std::string_view(argv[1]) == "-h")) {
        std::cout << usage;
        return 0;
    }
    auto command = vulhost::parseCommand(argc, argv, false);
    const auto out = vulhost::outputDirectory(command.out);
    std::filesystem::path request;
    if (!command.exportMissingUnit.empty()) {
        request = vulhost::outputDirectory(command.exportMissingUnit);
        command.input.missing = std::make_shared<vulir::MissingUnit>();
    }
    vulhost::DraftHost host(command.input);
    auto options = host.options(command.backend, out, request);
    try {
        auto candidate = vulir::captureStatic(host.revision(), std::move(options));
        vulir::saveStatic(candidate, out);
        std::cout << "Valid " << command.backend << " " << candidate.id() << '\n';
    } catch (const std::exception &error) {
        if (command.input.missing && vulir::diagnose({}, error).code == vulir::ErrorCode::IR_PROVIDER)
            command.input.missing->publish(request);
        throw;
    }
    return 0;
} catch (const std::invalid_argument &error) {
    std::cerr << "vulir2static: " << error.what() << '\n' << usage;
    return 2;
} catch (const std::exception &error) {
    std::cerr << "vulir2static: " << error.what() << '\n';
    return 1;
}
