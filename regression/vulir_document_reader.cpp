// This process has no converter, editor, or Core. Its stdout is the re-encoded document.
#include "vulir/draft.hpp"
#include <fstream>
#include <iostream>

int main(int argc, char **argv) {
    using namespace vulir;
    if (argc != 2 && !(argc == 3 && string(argv[2]) == "--draft")) return 2;
    auto report = [&](const Diagnostic &error) {
        std::cerr << argv[1] << " " << error.name() << " " << error.path << " " << error.message << '\n';
        return 1;
    };
    std::ifstream input(argv[1], std::ios::binary);
    if (!input) return 2;
    string bytes(std::istreambuf_iterator<char>{input}, {});
    auto loaded = decodeDraft(bytes);
    if (!loaded.ok()) return report(loaded.status);
    if (argc == 2) {
        auto status = checkSyntax(*loaded.value);
        if (!status.ok()) return report(status);
    }
    auto encoded = encodeDraft(*loaded.value);
    if (!encoded.ok()) return report(encoded.status);
    std::cout << *encoded.value;
    return 0;
}
