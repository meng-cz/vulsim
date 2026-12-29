// Old combined hosts could bind both overloads without static_capture.hpp.
#include "vulir/static.hpp"
#include "vulir/project.hpp"

namespace {
using Freeze = vulir::StaticSnapshot(vulir::Revision);
using FreezeWithOptions = vulir::StaticSnapshot(vulir::Revision, vulir::BuildOptions);
[[maybe_unused]] constexpr Freeze *legacyFreeze = vulir::freezeStatic;
[[maybe_unused]] constexpr FreezeWithOptions *legacyFreezeOptions = vulir::freezeStatic;
} // namespace

#include "publication_symbols.hpp"
#include "build_host.hpp"
#include "vulir/staticizer.hpp"
#include "vulir/static/capture_bridge.hpp"
#include "vulir/emission.hpp"

#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using namespace vulir;
using statics::Records;
using vulcomponent::BuildTarget;

namespace {
string mode, calls;
fs::path substitute;
void enter(const string &event) {
    if (!calls.empty()) calls += ',';
    calls += event;
}
void backend(const string &route, const fs::path &directory) {
    enter(route);
    if (mode == "fail" || mode == "candidate") {
        std::ofstream(directory / "partial") << "failed generation";
        throw std::runtime_error("injected backend failure");
    }
}
} // namespace

// GNU --wrap only redirects cross-object references. The caller and the
// production implementation remain separate, including at -O0. The project
// pointer is the implicit first argument of Project::analyze on the host ABI.
Analysis realAnalyze(const Project *, const BuildOptions &) asm("__real_" SYMBOL_ANALYZE);
Analysis wrapAnalyze(const Project *, const BuildOptions &) asm("__wrap_" SYMBOL_ANALYZE);
Analysis wrapAnalyze(const Project *project, const BuildOptions &options) {
    enter("analyze");
    return realAnalyze(project, options);
}

Records realRecords(const VulStaticProject &, const BuildOptions &, const BuildTarget &, bool)
    asm("__real_" SYMBOL_RECORDS);
Records wrapRecords(const VulStaticProject &, const BuildOptions &, const BuildTarget &, bool)
    asm("__wrap_" SYMBOL_RECORDS);
Records wrapRecords(const VulStaticProject &project, const BuildOptions &options,
                    const BuildTarget &target, bool timing) {
    enter("capture");
    auto records = realRecords(project, options, target, timing);
    // Corrupt the producer's in-memory representation before its ID is computed.
    // A reader-only negative test would miss a candidate skipping validation.
    if (mode == "stale-header") {
        std::ofstream file(options.driver_headers.at("local_test.hpp"), std::ios::app);
        file.exceptions(std::ios::failbit | std::ios::badbit);
        file << "// concurrent edit\n";
    }
    auto &doc = records.manifest;
    if (mode == "timing") doc.at("inputs").erase("timing");
    if (mode == "blob") records.blobs.begin()->second += "changed";
    if (mode == "code") doc.at("driver").at("simulation").at("code") = {{"lang","vulcppb64"},{"text","YR=="}};
    if (mode == "connection") doc.at("instances").at(0).at("connections").at(0).at("to").at("port") = "missing";
    if (mode == "schedule") doc.at("execution").at("domains").at(0).at("updates").at(0).at("order").erase(0);
    return records;
}

StaticSnapshot realLoad(const fs::path &) asm("__real_" SYMBOL_READBACK);
StaticSnapshot wrapLoad(const fs::path &) asm("__wrap_" SYMBOL_READBACK);
StaticSnapshot wrapLoad(const fs::path &path) {
    enter("read");
    if (mode == "substitute") return realLoad(substitute);
    return realLoad(path);
}

void realSim(const VulEmissionProject &, const fs::path &, const EmitOptions &) asm("__real_" SYMBOL_SIM);
void wrapSim(const VulEmissionProject &, const fs::path &, const EmitOptions &) asm("__wrap_" SYMBOL_SIM);
void wrapSim(const VulEmissionProject &project, const fs::path &path, const EmitOptions &options) {
    backend("sim", path);
    realSim(project, path, options);
}

void realRtl(const VulEmissionProject &, const fs::path &, const EmitOptions &, const PipelineTimingConfig &)
    asm("__real_" SYMBOL_RTL);
void wrapRtl(const VulEmissionProject &, const fs::path &, const EmitOptions &, const PipelineTimingConfig &)
    asm("__wrap_" SYMBOL_RTL);
void wrapRtl(const VulEmissionProject &project, const fs::path &path, const EmitOptions &options,
             const PipelineTimingConfig &timing) {
    backend(options.circt ? "circt" : "rtl", path);
    realRtl(project, path, options, timing);
}

int main(int argc, char **argv) try {
    if (argc != 5 && argc != 6) return 2;
    mode = argv[1];
    const string route = argv[2];
    vulhost::Input input;
    input.ir = argv[3];
    input.trackFiles = true;
    const fs::path out = argv[4];
    if (mode == "stale-header" && argc == 6) input.headers["local_test.hpp"] = argv[5];
    else if (argc == 6) substitute = argv[5];
    if (mode == "generate") {
        vulhost::Session(input).generate(route, out);
    } else if (mode == "publish" || mode == "fail" || mode == "substitute") {
        vulhost::Session(input).exportStatic(route, out);
    } else {
        vulhost::DraftHost host(input);
        auto options = host.options(route, out);
        if (mode == "stale") options.providerVersion = [counter=0]() mutable { return ++counter; };
        saveStatic(captureStatic(host.revision(), options), out);
    }
    std::cout << calls << '\n';
    return 0;
} catch (const std::exception &error) {
    std::cout << calls << '\n';
    std::cerr << error.what() << '\n';
    return 1;
}
