#include "generator_detail.hpp"
#include "errormsg.hpp"

#include <openssl/evp.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cerrno>
#include <cstdlib>
#include <fstream>

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

namespace vulcomponent {
namespace fs = std::filesystem;
namespace {
class Sha256 {
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context{EVP_MD_CTX_new(), EVP_MD_CTX_free};
    static void check(bool ok) {
        if (!ok) throw VulException("Failed to compute component digest");
    }

public:
    Sha256() { check(context && EVP_DigestInit_ex(context.get(), EVP_sha256(), nullptr)); }

    void update(std::string_view s) {
        check(EVP_DigestUpdate(context.get(), s.data(), s.size()));
    }

    std::string finish() {
        unsigned char bytes[EVP_MAX_MD_SIZE];
        unsigned int size = 0;
        check(EVP_DigestFinal_ex(context.get(), bytes, &size));
        static constexpr auto digits = "0123456789abcdef";
        std::string hex;
        hex.reserve(2 * size);
        for (unsigned int i = 0; i < size; ++i) {
            hex += digits[bytes[i] >> 4];
            hex += digits[bytes[i] & 15];
        }
        return hex;
    }
};

std::string hashFile(const fs::path &file) {
    std::ifstream stream(file, std::ios::binary);
    std::array<char, 65536> buffer;
    Sha256 hash;
    while (stream) {
        stream.read(buffer.data(), buffer.size());
        hash.update({buffer.data(), static_cast<size_t>(stream.gcount())});
    }
    if (!stream.eof() || stream.bad()) throw VulException("Cannot read component file " + file.string());
    return hash.finish();
}

class Pipe {
    int ends[2]{};
public:
    Pipe() {
        if (pipe2(ends, O_CLOEXEC) != 0) throw VulException("Cannot open generator log pipe");
    }
    int reader() const { return ends[0]; }
    int writer() const { return ends[1]; }
    void closeWriter() {
        if (ends[1] >= 0) close(ends[1]);
        ends[1] = -1;
    }
    ~Pipe() { close(ends[0]); closeWriter(); }
};
} // namespace

std::string digest(std::string_view bytes) {
    Sha256 hash;
    hash.update(bytes);
    return hash.finish();
}

namespace detail {

std::vector<std::string> treeFiles(const fs::path &root, const fs::path &exclude, bool package) {
    if (!fs::is_directory(fs::symlink_status(root)))
        throw VulException("Unsupported component file type: " + root.string());
    // Include normalized relative names as well as bytes. ZIP timestamps,
    // directory iteration order and extraction paths are deliberately absent.
    const fs::path skip = exclude.empty() ? fs::path{} : fs::weakly_canonical(fs::absolute(exclude));
    std::vector<std::string> names;
    for (auto it = fs::recursive_directory_iterator(root); it != fs::recursive_directory_iterator(); ++it) {
        const auto status = it->symlink_status();
        if (!fs::is_directory(status) && !fs::is_regular_file(status))
            throw VulException("Unsupported component file type: " + it->path().string());
        if (it->path() == skip && fs::is_directory(status)) {
            it.disable_recursion_pending();
            continue;
        }
        auto name = it->path().lexically_relative(root).generic_string();
        if (package && name == ".vulcomp-stubs.json") continue;
        relativeFile(name);
        if (!fs::is_directory(status)) names.push_back(std::move(name));
    }
    std::sort(names.begin(), names.end());
    return names;
}

std::string treeDigest(const fs::path &root, const fs::path &exclude, bool package) {
    if (fs::is_regular_file(fs::symlink_status(root))) return hashFile(root);
    Sha256 hash;
    for (const auto &name : treeFiles(root,exclude,package)) {
        hash.update(name);
        hash.update(std::string_view("\0", 1));
        hash.update(hashFile(root / name));
    }
    return hash.finish();
}

void invoke(const fs::path &script, const fs::path &work, const fs::path &input,
            const fs::path &output, const fs::path &sdk, int timeout, const fs::path &log) {
    fs::path command = script;
    const bool python = script.extension() == ".py";
    if (python) {
        command = "python3";
    } else if (access(script.c_str(), X_OK) != 0) {
        // ZIP extraction intentionally does not restore permission bits.
        command = work / "generator";
        fs::copy_file(script, command);
        fs::permissions(command, fs::perms::owner_all);
    }
    std::vector<std::string> argv{command.string()};
    if (python) argv.insert(argv.end(), {"-B", script.string()});
    argv.insert(argv.end(), {"--input", input.string(), "--output", output.string()});
    runProcess(std::move(argv), work, timeout, log, sdk);
}

void runProcess(std::vector<std::string> argv, const fs::path &work, int timeout,
                const fs::path &log, const fs::path &sdk) {
    if (timeout < 1) throw VulException("Process timeout must be positive");
    std::ofstream stream(log);
    if (!stream) throw VulException("Cannot open log " + log.string());
    std::vector<char *> args;
    for (auto &arg : argv) args.push_back(arg.data());
    args.push_back(nullptr);

    Pipe pipe;
    auto pid = fork();
    if (pid < 0) throw VulException("Cannot launch " + argv.front());
    if (pid == 0) {
        if (setpgid(0, 0) || chdir(work.c_str()) || dup2(pipe.writer(), STDOUT_FILENO) < 0 ||
            dup2(pipe.writer(), STDERR_FILENO) < 0) _exit(126);
        if (!sdk.empty() && (setenv("PYTHONPATH", sdk.c_str(), 1) ||
            setenv("PYTHONNOUSERSITE", "1", 1) || setenv("PYTHONHASHSEED", "0", 1))) _exit(126);
        execvp(args.front(), args.data());
        _exit(127);
    }
    pipe.closeWriter();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeout);
    int status = 0;
    bool exited = false, eof = false;
    constexpr size_t limit = 1024 * 1024;
    size_t remaining = limit;
    // Drain excess bytes as well. A verbose subprocess must neither grow logs
    // without bound nor get stuck on a full pipe while the parent waits.
    while (!exited || !eof) {
        if (std::chrono::steady_clock::now() >= deadline) {
            kill(-pid, SIGKILL);
            if (!exited) {
                kill(pid, SIGKILL);
                while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            }
            throw VulException("timeout after " + std::to_string(timeout) + " s");
        }
        if (!exited) {
            auto result = waitpid(pid, &status, WNOHANG);
            if (result < 0 && errno != EINTR) throw VulException("Cannot wait for " + argv.front());
            exited = result == pid;
        }
        if (eof && exited) break;
        pollfd fd{eof ? -1 : pipe.reader(), POLLIN, 0};
        if (poll(&fd, 1, 10) > 0) {
            char bytes[8192];
            auto count = read(pipe.reader(), bytes, sizeof(bytes));
            if (count == 0) eof = true;
            if (count <= 0) continue;
            size_t saved = std::min(remaining, static_cast<size_t>(count));
            if (saved) stream.write(bytes, saved);
            remaining -= saved;
        }
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        throw VulException(WIFEXITED(status) ? "exit status " + std::to_string(WEXITSTATUS(status))
                                            : "signal " + std::to_string(WTERMSIG(status)));
}
} // namespace detail
} // namespace vulcomponent
