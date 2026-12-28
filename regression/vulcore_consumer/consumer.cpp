#include "vulir/snapshot.hpp"
#include <iostream>
#include <fstream>
#include <sstream>

int main(int argc, char **argv) try {
    if (argc < 2) return 2;
#if !defined(VUL_SIM) && !defined(VUL_RTL)
    if (argc == 3 && std::string(argv[1]) == "--view") {
        std::ostringstream bytes;
        bytes << std::ifstream(argv[2],std::ios::binary).rdbuf();
        std::cout << vulir::DesignView(bytes.str()).json() << '\n';
        return 0;
    }
#endif
    auto snapshot = vulir::loadSnapshot(argv[1]);
#if !defined(VUL_SIM) && !defined(VUL_RTL)
    if (argc == 4 && std::string(argv[2]) == "--copy") {
        vulir::saveSnapshot(snapshot,argv[3]);
        if (vulir::loadSnapshot(argv[3]).id() != snapshot.id()) return 16;
    }
#endif
    auto wrong = snapshot.request();
    wrong.target.release = !wrong.target.release;
    try { vulir::analyzeSnapshot(snapshot, &wrong); return 4; }
    catch (const std::exception &error) {
        if (std::string(error.what()).find("request mismatch") == std::string::npos) throw;
    }
    if (!wrong.topActuals.empty()) {
        wrong = snapshot.request();
        wrong.topActuals.front().value = "99";
        try { vulir::analyzeSnapshot(snapshot, &wrong); return 11; }
        catch (const std::exception &error) {
            if (std::string(error.what()).find("request mismatch") == std::string::npos) throw;
        }
    }
    std::ostringstream events;
    vulir::ReplayHost host;
    host.events = &events;
    host.temporaryDirectory = std::filesystem::temp_directory_path();
    auto build = vulir::analyzeSnapshot(snapshot, &snapshot.request(), host);
    if (!build.requestId() || events.str().find("Total instances:") == std::string::npos) return 5;
    auto nav = build.navigation();
    if (nav.revision || nav.snapshotId!=snapshot.id() || nav.requestId!=build.requestId() || nav.records.empty()) return 14;
    for (size_t i=0;i<nav.records.size();++i) {
        const auto &item = nav.at(i);
        if (item.top || item.synthetic) continue;
        auto ids=nav.find(item.declaration);
        if (std::find(ids.begin(),ids.end(),i)==ids.end()) {
            std::cerr << "Cannot resolve declaration for " << item.name << " at record " << i << "\n";
            return 15;
        }
    }
    const auto stats = build.componentActivity();
    if (stats.describe || stats.generate || stats.cacheHits) return 10;
    std::cout << build.view().json() << '\n';
#if defined(VUL_SIM) || defined(VUL_RTL)
    if (argc != 3) return 2;
    const auto view = build.view();
    const auto old = view.json();
    vulir::DirectorySink sink(argv[2]);
#ifdef VUL_SIM
    auto emit = [](auto &b, auto &s) { return vulir::emitSim(b, s); };
#else
    auto emit = [](auto &b, auto &s) { return vulir::emitRtl(b, s); };
#endif
    auto result = emit(build, sink);
    if (!result.ok()) throw std::runtime_error(result.status.message);
    if (build.view().json() != old || view.json() != old) return 6;
    // A second publish to the occupied destination must leave it intact.
    auto failed = emit(build, sink);
    if (failed.ok() || failed.state != vulir::ProjectState::Valid) return 12;
    if (snapshot.request().entry.top == "Counter" || snapshot.request().target.backend == "sim") {
        vulir::MemorySink memory;
        if (!emit(build,memory).ok()) return 7;
        namespace fs = std::filesystem;
        size_t count = 0;
        for (auto &file : fs::recursive_directory_iterator(argv[2])) {
            if (!file.is_regular_file()) continue;
            ++count;
            const auto name = file.path().lexically_relative(argv[2]).generic_string();
            std::ifstream in(file.path(), std::ios::binary);
            std::ostringstream bytes;
            bytes << in.rdbuf();
            bool executable = (file.status().permissions() & fs::perms::owner_exec) != fs::perms::none;
            const auto &expected = memory.output.files.at(name);
            const auto actual = bytes.str();
            if (expected != actual) {
                const auto offset = std::mismatch(expected.begin(),expected.end(),actual.begin(),actual.end()).first - expected.begin();
                throw std::runtime_error("sink mismatch " + name + " at byte " + std::to_string(offset) +
                    " memory=" + expected.substr(offset,120) + " disk=" + actual.substr(offset,120));
            }
            if (memory.output.executables.contains(name) != executable)
                throw std::runtime_error("sink mode mismatch " + name);
        }
        if (count != memory.output.files.size()) return 9;
    }
#endif
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
