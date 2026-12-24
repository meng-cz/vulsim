// This executable only links the VulCPP frontend and model. Loading a
// project must require neither the evaluator nor a component generator.
#include "vulcpp/project_parser.hpp"
#include "vulir/validate.hpp"
#include <iostream>
#include <stdexcept>

namespace {
void check(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}
} // namespace

int main(int argc, char **argv) try {
    check(argc == 2, "expected project path");
    auto project = vulcpp::readProject({}, argv[1], {});
    const auto &design = project.design();
    vulir::validate(design.document);
    const auto &top = design.document.units.back();
    const auto &param = top.decls.at(0);
    check(param.attrs.at("default") == "UNBOUND + 1", "premature expression evaluation");
    const auto &span = design.document.origins.at(param.id).at(0);
    const auto &bytes = design.environment.sources.at(top.id).declarations.at(param.id);
    check(span.start.line == 1 && span.start.column == 7 && span.end.column == 16 &&
          bytes.line == 1 && bytes.column == 11, "UTF-16 origin and compiler byte offset");
    const auto &branch = top.decls.at(1);
    check(branch.kind == "when" && branch.attrs.at("expr") == "false" &&
          branch.decls.at(0).attrs.at("module") == "Missing", "premature branch pruning");
    auto example = vulcpp::readProject({}, {}, "example/prodcon/Main.utb");
    auto consumer = example.lookup()("Consumer");
    check(consumer && consumer->unit.decls.size() == 4 && consumer->unit.decls.back().kind == "version",
          "unselected version unavailable");
    auto frozen = example.readRevision();
    check(example.execute(vulir::ReplaceDesign{{}}).ok() && !example.lookup() &&
          example.undo().ok() && example.lookup()("Consumer") && example.redo().ok() && !example.lookup() &&
          frozen.lookup("Consumer"), "lookup survived replacement or lost history");
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
