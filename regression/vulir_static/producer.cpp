#include "vulir/static_capture.hpp"
#include "vulir/emission.hpp"
#include "vulcpp/project_parser.hpp"
#include "vcpp.hpp"
#include "pipeline_config.hpp"

#include <fstream>
#include <iostream>
#include <type_traits>

namespace fs = std::filesystem;
using namespace vulir;

namespace {
static_assert(!std::is_convertible_v<VulStaticProject &, const VulEmissionProject &>);

// Bind the original function types explicitly. Calling a lower-level overload
// through an implicit conversion used to bypass static input assembly.
void writeDirect(const Project &project, const BuildOptions &opts, const fs::path &output) {
    using Sim = void(VulStaticProject &, const fs::path &, const EmitOptions &);
    using Rtl = void(VulStaticProject &, const fs::path &, const EmitOptions &, const PipelineTimingConfig &);
    Sim &sim = vulir::emitSim;
    Rtl &rtl = vulir::emitRtl;
    auto built = project.analyze(opts);
    if (!built.ok()) throw std::runtime_error(built.status.message);
    fs::create_directories(output);
    EmitOptions options = opts;
    if (opts.backend == VulComponentBackend::Simulation) {
        sim(built.project, output, options);
    } else {
        options.test_driver = true;
        // The filename is diagnostic metadata. The caller owns the loaded model.
        const auto file = output.parent_path() / "pipeline-delays.json";
        fs::copy_file(opts.config_dir / file.filename(), file);
        const auto timing = loadPipelineConfig(file);
        fs::remove(file);
        rtl(built.project, output, options, timing);
    }
}

Project counter(bool dead, bool changed) {
    Project p;
    Node query{"query","q",{{"name","readValue"},{"type","Int<WIDTH>"}}};
    query.body = Code{changed ? "return 2;" : "return 1;"};
    Unit module{"module","c","Counter",{{"parameter","w",{{"name","WIDTH"},{"default","8"}}},query}};
    if (dead) {
        Node branch{"when","off",{{"expr","false"}}};
        branch.decls = {{"instance","dead",{{"module","Missing"},{"name","dead"}}},
                        {"rom","unused",{{"name","unused"},{"data_width","8"},{"size","4"},{"init","unused"}}}};
        module.decls.push_back(branch);
        if (!p.execute(AddImport{{"asset","unused"}}).ok()) throw std::runtime_error("AddImport failed");
    }
    if (!p.execute(AddUnit{module}).ok() || !p.execute(SelectTop{"Counter"}).ok())
        throw std::runtime_error("Counter setup failed");
    return p;
}

void writeReference(const GeneratedFiles &result, const fs::path &output) {
    if (!result.ok()) throw std::runtime_error(result.status.message);
    for (const auto &[name,bytes] : result.files) {
        const auto path = outputPath(output,name);
        fs::create_directories(path.parent_path());
        std::ofstream file(path,std::ios::binary);
        file.exceptions(std::ios::badbit | std::ios::failbit);
        file << bytes;
        if (result.executables.contains(name))
            fs::permissions(path,fs::perms::owner_exec,fs::perm_options::add);
    }
}
} // namespace

int main(int argc, char **argv) try {
    if (argc < 4) return 2;
    const fs::path source = fs::absolute(argv[1]), output = fs::absolute(argv[2]);
    const string route = argv[3];
    if (route != "sim" && route != "rtl" && route != "circt") return 2;
    BuildOptions opts;
    opts.backend = route == "sim" ? VulComponentBackend::Simulation : VulComponentBackend::RTL;
    opts.circt = route == "circt";
    opts.library = (source / "vullib").string();
    opts.config_dir = source / "config";
    opts.packages = vulcpp::readPackage;
    bool trust = false, inMemory = false, moduleOnly = false, direct = false;
    for (int i = 4; i < argc; ++i) {
        const string flag = argv[i];
        if (flag == "--release") opts.release = true;
        else if (flag == "--test-driver") opts.test_driver = true;
        else if (flag == "--journal") opts.journal = true;
        else if (flag == "--trust") trust = true;
        else if (flag == "--counter") inMemory = true;
        else if (flag == "--module-only") moduleOnly = true;
        else if (flag == "--direct") direct = true;
        else if (flag == "--trace" && i+1 < argc) opts.trace_line = argv[++i];
        else if (flag == "--break" && i+1 < argc) opts.break_line = argv[++i];
        else if (flag == "--break-cycles" && i+1 < argc) opts.break_cycles = std::stoull(argv[++i]);
        else return 2;
    }

    Project project;
    if (inMemory) {
        opts.topActuals = {{"WIDTH","int","13"}};
        project = counter(true,false);
    } else {
        const auto library = source / "library";
        if (fs::exists(library)) {
            opts.imports = vulcomponent::Imports({}, {library.string()});
            if (trust) opts.imports.options.trust = {library.string()};
            opts.imports.options.cache = source / "cache";
        }
        vulcpp::Search search{opts.imports.candidates,opts.imports.directories,opts.imports.options.cache};
        for (const auto &[slot,kind] : opts.imports.slots) search.imports.push_back({kind,slot});
        const auto design = source / "design";
        project = vulcpp::readProject({},moduleOnly ? (design / "Top.vul").string() : "",
                                       moduleOnly ? "" : (design / "Main.utb").string(),std::move(search));
    }
    const auto before = project.revision();
    auto snapshot = freezeStatic(project.readRevision(),opts);
    if (project.revision() != before) throw std::runtime_error("freezeStatic changed revision");
    if (inMemory) {
        if (freezeStatic(counter(false,false).readRevision(),opts).id() != snapshot.id())
            throw std::runtime_error("Unselected branch changed snapshot ID");
        if (freezeStatic(counter(true,true).readRevision(),opts).id() == snapshot.id())
            throw std::runtime_error("Effective behavior change did not change snapshot ID");
        auto stale = opts;
        stale.providerVersion = [token=0]() mutable { return ++token; };
        try {
            freezeStatic(project.readRevision(),stale);
            throw std::runtime_error("Accepted inconsistent provider");
        } catch (const std::exception &error) {
            if (string(error.what()).find("provider changed") == string::npos) throw;
        }
    }
    saveStatic(snapshot,output / "snapshot");
    writeReference(route == "sim" ? project.simgen(opts) : project.rtlgen(opts),output / "reference");
    if (direct) writeDirect(project, opts, output / "direct");
    std::cout << "snapshot=" << snapshot.id() << '\n';
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
