#include "vulir/snapshot.hpp"
#include "vulcpp/project_parser.hpp"
#include "vcpp.hpp"
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using namespace vulir;

int main(int argc, char **argv) try {
    if (argc != 5) return 2;
    const fs::path source = argv[1], output = argv[2];
    const string name = argv[3], backend = argv[4];
    const bool sim = backend == "sim";
    BuildOptions opts;
    opts.backend = sim ? VulComponentBackend::Simulation : VulComponentBackend::RTL;
    opts.journal = name == "prodcon";
    opts.circt = backend == "circt";
    opts.release = backend == "release";
    opts.packages = vulcpp::readPackage;
    Project p;
    if (name.starts_with("counter")) {
        Node query{"query","q",{{"name","readValue"},{"type","Int<WIDTH>"}}};
        query.body = Code{"return 1;"};
        Unit counter{"module","c","Counter", {{"parameter","w",{{"name","WIDTH"},{"default","8"}}}, query}};
        Node branch{"when","off",{{"expr","false"}}};
        branch.decls = {{"instance","dead",{{"module","Missing"},{"name","dead"}}},
                        {"rom","unused",{{"name","unused"},{"data_width","8"},{"size","4"},{"init","unused"}}}};
        counter.decls.push_back(branch);
        p.execute(AddImport{{"asset","unused"}});
        p.execute(AddUnit{counter});
        const string width = name.substr(7);
        opts.topActuals = {{"WIDTH","int",width}};
        if (sim) {
            query.id = "read";
            query.attrs["type"] = "Int<" + width + ">";
            query.body.reset();
            Unit harness{"harness","bench","",{query, {"simulation","body"}}};
            harness.decls.back().body = Code{"sim_reset(); sim_nextcycle();"};
            harness.actuals = opts.topActuals;
            p.execute(AddUnit{harness});
            p.execute(SelectTop{"Counter","bench"});
        } else p.execute(SelectTop{"Counter"});
    } else {
        if (fs::exists(source / "library")) {
            opts.imports = vulcomponent::Imports({}, {(source / "library").string()});
            opts.imports.options.trust = {(source / "library").string()};
            opts.imports.options.cache = source / "cache";
        }
        vulcpp::Search search{opts.imports.candidates, opts.imports.directories, opts.imports.options.cache};
        for (auto &[slot,kind] : opts.imports.slots) search.imports.push_back({kind,slot});
        p = vulcpp::readProject({}, {}, (source / "design/Main.utb").string(), std::move(search));
    }

    auto before = p.revision();
    auto baseline = p.analyze(opts);
    if (!baseline.ok()) throw std::runtime_error(baseline.status.message);
    fs::create_directories(output);
    std::ofstream(output / "reference.json") << baseline.view().json();
    auto reference = sim ? p.simgen(opts) : p.rtlgen(opts);
    if (!reference.ok()) throw std::runtime_error(reference.status.message);
    for (auto &[file,bytes] : reference.files) {
        auto path = output / "reference" / file;
        fs::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary) << bytes;
    }
    auto snapshot = captureSnapshot(p.readRevision(), opts);
    if (p.revision() != before) throw std::runtime_error("capture edited project");
    saveSnapshot(snapshot, output / "snapshot");
    if (name == "rom") {
        std::ofstream(source / "design/board/data.hex") << "33\n";
        auto refreshed = captureSnapshot(p.readRevision(), opts);
        if (refreshed.id() == snapshot.id() || p.revision() != before) return 10;
        saveSnapshot(refreshed, output / "refreshed");
    }
    if (name == "prodcon") {
        auto modified = opts;
        modified.providerVersion = [token=0]() mutable { return ++token; };
        try { captureSnapshot(p.readRevision(),modified); return 12; }
        catch (const std::exception &error) {
            if (string(error.what()).find("provider changed") == string::npos) throw;
        }
        auto input = p.readRevision();
        input.lookup = [lookup = input.lookup, source](const string &module) {
            auto unit = lookup(module);
            std::ofstream(source / "design/Unexpected.vul") << "// changed index";
            return unit;
        };
        try { captureSnapshot(std::move(input),opts); return 11; }
        catch (const std::exception &error) {
            if (string(error.what()).find("changed during capture") == string::npos) throw;
        }
    }
    if (name.starts_with("counter")) {
        auto branch = p.execute(GetNode{"off"}).get<Node>();
        branch.attrs["expr"] = "true";
        if (!p.execute(UpdateNode{branch}).ok()) return 3;
        try { captureSnapshot(p.readRevision(), opts); return 4; }
        catch (const std::exception &error) {
            if (string(error.what()).find("unused") == string::npos) throw;
        }
        if (!p.execute(RemoveNode{"unused"}).ok()) return 5;
        try { captureSnapshot(p.readRevision(), opts); return 13; }
        catch (const std::exception &error) {
            if (string(error.what()).find("Missing") == string::npos) throw;
        }
        if (!p.undo().ok() || !p.redo().ok()) return 5;
        saveSnapshot(snapshot, output / "snapshot");
    }
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
