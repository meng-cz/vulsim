// Never encode the reference. Compare all members recursively, including
// optional presence, source spans, and order, against the reader's output.
#include "vulcpp/convert.hpp"
#include "vulir/draft.hpp"
#include <iostream>

int main(int argc, char **argv) {
    using namespace vulir;
    if (argc != 3 && argc != 4) return 2;
    auto expected = string(argv[1]) == "--unit"
        ? vulcpp::convertUnit(argv[2])
        : vulcpp::convertProject({}, argc == 4 ? argv[3] : "", argv[2]);
    if (!expected.ok()) {
        std::cerr << expected.status.message << '\n';
        return 1;
    }
    string bytes(std::istreambuf_iterator<char>{std::cin}, {});
    auto actual = decodeDraft(bytes);
    if (!actual.ok() || expected.value->document != *actual.value) {
        std::cerr << argv[2] << " differs from in-memory Document " << actual.status.message << '\n';
        return 1;
    }
}
