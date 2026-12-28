#include "build_host.hpp"
#include <iostream>

namespace {
using std::string;
constexpr auto usage =
    "Usage: vulbuild --ir FILE --backend sim|rtl|circt [--emit-static] -o OUT [-c FILE] [-C DIR] [--asset SLOT=PATH] [--header NAME=FILE]\n"
    "       vulbuild --snapshot DIR -o OUT\n"
    "       vulbuild --static DIR -o OUT\n"
    "Use --emit-static to freeze the selected target and --static to generate from it.\n"
    "Imports, asset and private driver header bindings may be repeated. OUT must be new or empty.\n";
}

int main(int argc, char **argv) try {
    if (argc == 2 && (string(argv[1]) == "--help" || string(argv[1]) == "-h")) {
        std::cout << usage;
        return 0;
    }
    vulhost::Input input;
    string snapshot, staticInput, backend, out;
    bool emitStatic = false;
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
        else if (arg == "--static") assign(staticInput);
        else if (arg == "--emit-static") {
            if (emitStatic) throw std::invalid_argument("Duplicate option " + arg);
            emitStatic = true;
        }
        else if (arg == "--backend") assign(backend);
        else if (arg == "-o" || arg == "--out") assign(out);
        else if (arg == "-c" || arg == "--component") input.components.push_back(value());
        else if (arg == "-C" || arg == "--component-lib") input.libraries.push_back(value());
        else if (arg == "--asset" || arg == "--header") {
            const auto binding = value();
            const auto pos = binding.find('=');
            const bool asset = arg == "--asset";
            if (!pos || pos == string::npos || pos + 1 == binding.size())
                throw std::invalid_argument(asset ? "Expected --asset SLOT=PATH" : "Expected --header NAME=FILE");
            auto &bindings = asset ? input.assets : input.headers;
            const auto name = binding.substr(0, pos);
            if (!bindings.emplace(name, binding.substr(pos + 1)).second)
                throw std::invalid_argument((asset ? "Duplicate asset slot " : "Duplicate header name ") + name);
        } else throw std::invalid_argument("Unknown option " + arg);
    }
    if (out.empty()) throw std::invalid_argument("Missing -o/--out");
    if (!snapshot.empty() || !staticInput.empty()) {
        if (!snapshot.empty() && !staticInput.empty())
            throw std::invalid_argument("--static and --snapshot are mutually exclusive");
        if (emitStatic || !input.ir.empty() || !backend.empty() || !input.components.empty() ||
            !input.libraries.empty() || !input.assets.empty() || !input.headers.empty())
            throw std::invalid_argument((snapshot.empty() ? string("--static") : string("--snapshot")) +
                                        " only accepts -o/--out");
        if (!staticInput.empty()) vulhost::buildStatic(staticInput, out);
        else vulhost::replay(snapshot, out);
    } else {
        if (input.ir.empty() || backend.empty()) throw std::invalid_argument("Expected --ir and --backend");
        vulhost::Session session(input);
        if (emitStatic) session.exportStatic(backend, out);
        else session.generate(backend, out);
    }
    return 0;
} catch (const std::invalid_argument &error) {
    std::cerr << "vulbuild: " << error.what() << '\n' << usage;
    return 2;
} catch (const std::exception &error) {
    std::cerr << "vulbuild: " << error.what() << '\n';
    return 1;
}
