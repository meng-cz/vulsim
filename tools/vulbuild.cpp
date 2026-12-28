#include "build_host.hpp"
#include <iostream>

namespace {
using std::string;
constexpr auto usage =
    "Usage: vulbuild --ir FILE --backend sim|rtl|circt -o OUT [-c FILE] [-C DIR] [--asset SLOT=PATH]\n"
    "       vulbuild --snapshot DIR -o OUT\n"
    "Component imports and asset bindings may be repeated. OUT must be new or empty.\n";
}

int main(int argc, char **argv) try {
    if (argc == 2 && (string(argv[1]) == "--help" || string(argv[1]) == "-h")) {
        std::cout << usage;
        return 0;
    }
    vulhost::Input input;
    string snapshot, backend, out;
    for (int i = 1; i < argc; ++i) {
        const string arg = argv[i];
        auto value = [&]() -> string {
            if (++i == argc || !*argv[i] || *argv[i] == '-')
                throw std::invalid_argument("Missing value for " + arg);
            return argv[i];
        };
        auto assign = [&](string &field) {
            if (!field.empty()) throw std::invalid_argument("Duplicate option " + arg);
            field = value();
        };
        if (arg == "--ir") assign(input.ir);
        else if (arg == "--snapshot") assign(snapshot);
        else if (arg == "--backend") assign(backend);
        else if (arg == "-o" || arg == "--out") assign(out);
        else if (arg == "-c" || arg == "--component") input.components.push_back(value());
        else if (arg == "-C" || arg == "--component-lib") input.libraries.push_back(value());
        else if (arg == "--asset") {
            const auto binding = value();
            const auto pos = binding.find('=');
            if (!pos || pos == string::npos || pos + 1 == binding.size())
                throw std::invalid_argument("Expected --asset SLOT=PATH");
            if (!input.assets.emplace(binding.substr(0, pos), binding.substr(pos + 1)).second)
                throw std::invalid_argument("Duplicate asset slot " + binding.substr(0, pos));
        } else throw std::invalid_argument("Unknown option " + arg);
    }
    if (out.empty()) throw std::invalid_argument("Missing -o/--out");
    if (!snapshot.empty()) {
        if (!input.ir.empty() || !backend.empty() || !input.components.empty() ||
            !input.libraries.empty() || !input.assets.empty())
            throw std::invalid_argument("--snapshot only accepts -o/--out");
        vulhost::replay(snapshot, out);
    } else {
        if (input.ir.empty() || backend.empty()) throw std::invalid_argument("Expected --ir and --backend");
        vulhost::Session(input).generate(backend, out);
    }
    return 0;
} catch (const std::invalid_argument &error) {
    std::cerr << "vulbuild: " << error.what() << '\n' << usage;
    return 2;
} catch (const std::exception &error) {
    std::cerr << "vulbuild: " << error.what() << '\n';
    return 1;
}
