#include "generator_detail.hpp"
#include "errormsg.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <sstream>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace vulcomponent {
namespace fs = std::filesystem;

fs::path detail::defaultCacheDirectory() {
    return fs::temp_directory_path() / ("vulcomp-cache-" + std::to_string(geteuid()));
}

namespace {

constexpr size_t maxJsonSize = 16 * 1024 * 1024;
constexpr int protocolVersion = 1;
// Bump when changing canonicalization, serialization or validation semantics.
constexpr int cacheVersion = 1;

std::string read(const fs::path &path) {
    if (!fs::is_regular_file(fs::symlink_status(path)) || fs::file_size(path) > maxJsonSize)
        throw VulException("Expected a regular file up to 16 MiB: " + path.string());
    std::ifstream in(path);
    std::ostringstream out;
    out << in.rdbuf();
    if (!in || in.bad()) throw VulException("Cannot read " + path.string());
    return out.str();
}

void write(const fs::path &path, const std::string &content) {
    std::ofstream out(path);
    if (!(out << content << std::flush)) throw VulException("Cannot write " + path.string());
}

void checkTrust(const Package &pkg, const GeneratorOptions &options) {
    for (const auto &token : options.trust) {
        if (token == pkg.digest || token == "sha256:" + pkg.digest) return;
        std::error_code error;
        auto root = fs::canonical(token, error);
        if (!error && fs::is_directory(root) &&
            std::mismatch(root.begin(), root.end(), pkg.origin.begin(), pkg.origin.end()).first == root.end())
            return;
    }
    throw VulException(pkg.module + " is not trusted (" + pkg.origin.string() +
                       ", sha256:" + pkg.digest + "). Authorize a reviewed directory or digest with --trust");
}

fs::path cacheRoot(const GeneratorOptions &options) {
    auto root = options.cache;
    if (root.empty()) {
        root = detail::defaultCacheDirectory();
        if (mkdir(root.c_str(), 0700) != 0 && errno != EEXIST)
            throw VulException("Cannot create cache " + root.string());
        struct stat st{};
        if (lstat(root.c_str(), &st) || !S_ISDIR(st.st_mode) || st.st_uid != geteuid() || (st.st_mode & 077))
            throw VulException("Expected a private generator cache " + root.string());
    } else fs::create_directories(root);
    auto dir = fs::canonical(root) / ("v" + std::to_string(cacheVersion));
    fs::create_directories(dir);
    return dir;
}

class FileLock {
    int fd_ = -1;
public:
    FileLock(const fs::path &path, bool blocking) {
        int fd = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (fd < 0) throw VulException("Cannot open generator lock " + path.string());
        while (flock(fd, LOCK_EX | (blocking ? 0 : LOCK_NB))) {
            if (errno == EINTR) continue;
            bool busy = errno == EWOULDBLOCK;
            close(fd);
            if (busy && !blocking) return;
            throw VulException("Cannot acquire generator lock " + path.string());
        }
        fd_ = fd;
    }
    explicit operator bool() const { return fd_ >= 0; }
    ~FileLock() { if (fd_ >= 0) close(fd_); }
};

bool validCache(const fs::path &path, const std::string &key) {
    try {
        if (!fs::is_directory(fs::symlink_status(path))) return false;
        return read(path / "checksum") == digest(key + detail::treeDigest(path / "artifact"));
    } catch (const std::exception &) {
        return false;
    }
}

void requireFields(const Json &obj, std::initializer_list<std::string_view> allowed) {
    if (!obj.is_object()) throw VulException("expected JSON object");
    for (const auto &[name,_] : obj.items())
        if (std::find(allowed.begin(), allowed.end(), name) == allowed.end())
            throw VulException("unexpected result field " + name);
}

void validateGenerated(const Json &response, const Json &request, const Implementation &impl) {
    const auto kind = response.at("kind").get<std::string>();
    const auto &outputs = impl.metadata->value.at("produces");
    auto backend = request.at("target").at("backend");
    if (std::find(outputs.begin(), outputs.end(), kind) == outputs.end() ||
        (kind != "vul" && kind != (backend == "sim" ? "cpp_model" : "sv")))
        throw VulException("undeclared or incompatible output kind " + kind);
    if (kind == "sv") {
        requireFields(response, {"protocol_version","kind","entry","module","parameters","ports",
                                 "sources","files","headers","data","dependencies"});
        if (response.at("module") != request.at("module") || !response.contains("sources"))
            throw VulException("generated SV requires the assigned module name and ordered sources");
    } else if (kind == "vul") {
        requireFields(response, {"protocol_version","kind","entry","private_modules","sources",
                                 "files","headers","data"});
    } else {
        requireFields(response, {"protocol_version","kind","entry","class","methods","dependencies","arbitration",
                                 "sources","files","headers","data"});
        if (!response.at("class").is_string() || !response.at("dependencies").is_object())
            throw VulException("expected model class name and scheduling dependencies");
    }
}

Json makeRequest(const Package &pkg, const Implementation *impl, const Json &spec, const BuildTarget &t) {
    Json request = {
        {"component",pkg.module}, {"version",pkg.version}, {"protocol_version",protocolVersion},
        {"operation",impl ? "generate" : "describe"}
    };
    for (const auto *key : {"semantic_key","parameters","types","type_table","options","derived","exports"})
        request[key] = spec.at(key);
    if (impl) {
        request["provider"] = impl->id;
        request["target"] = {{"backend",t.backend},{"route",t.route},{"family",t.family},
                             {"vendor",t.vendor},{"release",t.release}};
        request["spec"] = spec.at("spec");
        if (!spec.at("spec").at("incomplete").empty())
            throw VulException("Cannot run a generator with an incomplete interface");
    } else {
        request["schema"] = spec.at("schema");
    }
    return request;
}

} // namespace

struct Generators::Task {
    fs::path dir, entry, lock_file;
    std::unique_ptr<FileLock> lock;
    std::shared_ptr<const fs::path> owner;
    std::shared_ptr<const Package> generated;
    bool publish = false;
};

std::shared_ptr<Generators::Task> Generators::run(const Package &pkg, const Implementation *impl,
                                               const Json &spec, const BuildTarget &target) {
    // Describe and generate share exactly the same trust, isolation and cache
    // boundaries. Even a warm lookup requires authorization.
    std::lock_guard guard(mutex_);
    const auto provider = impl ? impl->id : std::string("describe");
    const auto context = "E_GENERATOR: " + pkg.module + "::" + provider;
    fs::path log;
    try {
        checkTrust(pkg, options);
        auto request = makeRequest(pkg, impl, spec, target);
        auto script = pkg.root / (impl ? impl->source :
            detail::relativeFile(pkg.metadata->value.at("interface").at("describe").get<std::string>()));
        if (!fs::is_regular_file(fs::symlink_status(script)))
            throw VulException("missing generator " + script.string());

        auto sdk = options.sdk.empty() ?
            fs::canonical("/proc/self/exe").parent_path() / "sdk" : fs::absolute(options.sdk);
        Json identity = {{"version",cacheVersion},{"request",request},{"closure",pkg.closure_digest}};
        // Source rendering affects both describe and generate. Include SDK
        // modules by name, without hashing local Python bytecode caches.
        for (const auto *name : {"vulcomp_sdk.py", "vulcomp_vul.py"}) {
            const auto file = sdk / name;
            if (fs::is_regular_file(file)) identity["sdk"][name] = detail::treeDigest(file);
        }
        const auto key = digest(identity.dump());
        if (auto old = tasks_.find(key); old != tasks_.end()) {
            ++cache_hits;
            return old->second;
        }
        // The full digest is an identifier-safe suffix, so there are no
        // short-name collisions and names never depend on discovery order.
        if (impl) request["module"] = pkg.module + "_g" + key;

        auto task = std::make_shared<Task>();
        const auto cache = cacheRoot(options);
        const bool persist = pkg.metadata->value.value("cache", true) &&
            (!impl || impl->metadata->value.value("cache", true));
        task->entry = cache / key;
        task->lock_file = cache / (key + ".lock");
        if (persist) {
            task->lock = std::make_unique<FileLock>(task->lock_file, false);
            if (!*task->lock) {
                // Builds can request A,B and B,A. Relinquish our pending locks
                // before waiting and recheck these keys at publication.
                for (auto &[_,pending] : tasks_) pending->lock.reset();
                task->lock = std::make_unique<FileLock>(task->lock_file, true);
            }
        }
        bool hit = persist && validCache(task->entry, key);
        if (hit) {
            task->dir = task->entry / "artifact";
            ++cache_hits;
            task->lock.reset();
            // A cold invocation already preserves stage/request.json in
            // the CLI workspace. A cache hit has no stage of its own.
            if (const char *workspace = std::getenv("VULCOMP_FAILURE_DIR"); workspace && *workspace) {
                const auto saved = fs::path(workspace) / "cached" / key;
                fs::create_directories(saved);
                write(saved / "request.json",request.dump(2));
            }
        } else {
            task->owner = detail::temporaryDirectory(cache);
            const auto &stage = *task->owner;
            task->dir = stage / "artifact";
            fs::create_directory(task->dir);
            fs::create_directory(stage / "work");
            write(stage / "request.json", request.dump(2));
            log = cache / (stage.filename().string() + ".log");
            if (impl) ++generate_calls;
            else ++describe_calls;
            detail::invoke(script, stage / "work", stage / "request.json",
                impl ? task->dir : task->dir / "spec.json", sdk, options.timeout, log);
            if (!fs::is_directory(fs::symlink_status(task->dir)))
                throw VulException("invalid generator output directory");
            // Reject symlinks and non-regular files before reading any output.
            detail::treeDigest(task->dir);
            task->publish = persist;
        }

        const auto result = Json::parse(read(task->dir / (impl ? "result.json" : "spec.json")));
        if (!result.at("protocol_version").is_number_integer() ||
            result.at("protocol_version") != protocolVersion)
            throw VulException("unsupported protocol_version");
        if (impl) {
            validateGenerated(result, request, *impl);
            auto artifact = std::make_shared<Package>(pkg);
            artifact->artifact_key = key;
            artifact->root = task->dir;
            artifact->staging = task->owner;
            artifact->simulation.clear();
            artifact->rtl.clear();
            auto body = detail::artifact(*artifact, result, result.at("kind").get<std::string>());
            body.id = impl->id;
            validateImplementation(*artifact, body);
            (target.backend == "sim" ? artifact->simulation : artifact->rtl).push_back(std::move(body));
            task->generated = std::move(artifact);
        } else {
            requireFields(result, {"protocol_version","interface","constraints"});
            if (result.contains("constraints")) {
                if (!result.at("constraints").is_array()) throw VulException("constraints must be an array");
                for (const auto &item : result.at("constraints"))
                    if (!item.at("ok").get<bool>())
                        throw VulException("E_CONSTRAINT: " + item.at("message").get<std::string>());
            }
            if (!hit) write(task->dir / "interface.vul", read(pkg.interface_file) +
                            "\n" + result.at("interface").get<std::string>() + "\n");
        }
        if (!log.empty() && fs::file_size(log) == 0) fs::remove(log);
        tasks_.emplace(key, task);
        return task;
    } catch (const std::exception &error) {
        const auto *vul = dynamic_cast<const VulException *>(&error);
        std::string reason = vul ? vul->getError().msg : error.what();
        // Preserve the failed constraint. Transport and malformed artifacts
        // share E_GENERATOR, including missing files in an output manifest.
        if (reason.starts_with("E_") && !reason.starts_with("E_CONSTRAINT:")) {
            const auto colon = reason.find(": ");
            if (colon != std::string::npos) reason.erase(0, colon + 2);
        }
        if (!log.empty() && fs::is_regular_file(log)) {
            const auto text = read(log);
            if (!text.empty()) reason += "\n" + text.substr(text.size() > 2048 ? text.size()-2048 : 0);
            if (const char *workspace = std::getenv("VULCOMP_FAILURE_DIR"); workspace && *workspace) {
                std::error_code ec;
                fs::copy_file(log,fs::path(workspace) / log.filename(),ec);
            }
        }
        throw VulException(context + ": " + reason + (log.empty() ? "" : " (log " + log.string() + ")"));
    }
}

fs::path Generators::describe(const Package &pkg, const Json &request, Extractions &sources) {
    auto task = run(pkg, nullptr, request, {});
    if (task->owner) sources.push_back(task->owner);
    return task->dir / "interface.vul";
}

std::shared_ptr<const Package> Generators::generate(const Package &pkg, const Implementation &impl,
                                                  const Json &request, const BuildTarget &target) {
    return run(pkg, &impl, request, target)->generated;
}

void Generators::publish() {
    std::lock_guard guard(mutex_);
    // Commit held keys first. Never wait for another process while holding a
    // lock it might need to finish its own validation pass.
    for (bool held : {true, false}) {
        for (auto &[key, task] : tasks_) {
            if (!task->publish || held != bool(task->lock)) continue;
            try {
                if (!held) task->lock = std::make_unique<FileLock>(task->lock_file, true);
                if (held || !validCache(task->entry, key)) {
                    auto publish = *task->owner / "publish";
                    fs::create_directory(publish);
                    fs::copy(task->dir, publish / "artifact", fs::copy_options::recursive);
                    write(publish / "checksum", digest(key + detail::treeDigest(publish / "artifact")));
                    // The old entry, if present, failed integrity checks.
                    fs::remove_all(task->entry);
                    fs::rename(publish, task->entry);
                }
                task->publish = false;
                task->lock.reset();
            } catch (const std::exception &error) {
                throw VulException("E_GENERATOR: cannot publish " + key + ": " + error.what());
            }
        }
    }
}
} // namespace vulcomponent
