#pragma once
#include "project.hpp"

namespace vulir {
// A normalized request uses logical file names only. Process facilities
// (search, generator authorization, output, logging) live in BuildOptions.
struct BuildRequest {
    Entry entry;
    vector<Binding> topActuals;
    vulcomponent::BuildTarget target;
    string program, trace_line, break_line;
    uint64_t break_cycles = 64;
    bool test_driver = false, journal = false, require_reachable = false;
    bool trace_file = false, break_file = false;
};
class BuildSnapshot {
public:
    struct Data;
    const string &id() const;
    const BuildRequest &request() const;
private:
    std::shared_ptr<const Data> data_;
    explicit BuildSnapshot(std::shared_ptr<const Data> data) : data_(std::move(data)) {}
    friend BuildSnapshot captureSnapshot(Revision, BuildOptions);
    friend BuildSnapshot loadSnapshot(const std::filesystem::path &);
    friend void saveSnapshot(const BuildSnapshot &, const std::filesystem::path &);
    friend class FrozenBuild;
};

BuildSnapshot captureSnapshot(Revision, BuildOptions = {});
void saveSnapshot(const BuildSnapshot &, const std::filesystem::path &);
BuildSnapshot loadSnapshot(const std::filesystem::path &);

class ArtifactSink {
protected:
    ArtifactSink() = default;
public:
    virtual ~ArtifactSink() = default;
    virtual std::filesystem::path destination() const { return {}; }
    virtual void publish(GeneratedFiles) {}
};
class DirectorySink final : public ArtifactSink {
    std::filesystem::path path_;
public:
    explicit DirectorySink(std::filesystem::path path) : path_(std::filesystem::absolute(path)) {}
    std::filesystem::path destination() const override { return path_; }
};
class MemorySink final : public ArtifactSink {
public:
    GeneratedFiles output;
    void publish(GeneratedFiles result) override { output = std::move(result); }
};
// Analysis uses the streams synchronously and retains no borrowed host state.
struct ReplayHost {
    std::filesystem::path temporaryDirectory;
    std::ostream *events = nullptr;
    std::ostream *explain = nullptr;
};
struct ComponentActivity {
    std::size_t describe = 0, generate = 0, cacheHits = 0;
};
class FrozenBuild {
    struct State;
    std::shared_ptr<State> state_;
    FrozenBuild(const BuildSnapshot &, const ReplayHost &);
    friend FrozenBuild analyzeSnapshot(const BuildSnapshot &, const BuildRequest *, const ReplayHost &);
    friend ProjectStatus emitSim(const FrozenBuild &, ArtifactSink &);
    friend ProjectStatus emitRtl(const FrozenBuild &, ArtifactSink &);
public:
    DesignView view() const;
    Navigation navigation() const;
    uint64_t requestId() const;
    ComponentActivity componentActivity() const;
};
FrozenBuild analyzeSnapshot(const BuildSnapshot &, const BuildRequest *expected = nullptr,
                            const ReplayHost &host = {});
ProjectStatus emitSim(const FrozenBuild &, ArtifactSink &);
ProjectStatus emitRtl(const FrozenBuild &, ArtifactSink &);
}
