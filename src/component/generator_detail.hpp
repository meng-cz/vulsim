#pragma once

#include "generator.hpp"

namespace vulcomponent::detail {
void checkManifestFields(const Json &manifest);
using Path = std::filesystem::path;
Path defaultCacheDirectory();
Path relativeFile(const std::string &name);
std::shared_ptr<const Path> temporaryDirectory(const Path &base);
std::vector<std::string> treeFiles(const Path &root, const Path &exclude, bool package = true);
std::string treeDigest(const Path &root, const Path &exclude = {}, bool package = false);
Implementation artifact(const Package &package, const Json &entry, const std::string &kind);
std::string modelScope(const Package &package);
void copyGeneratedModel(const Package &package, const Files &files, const Path &output);
void runProcess(std::vector<std::string> argv, const Path &work, int timeout, const Path &log,
                const Path &sdk = {});
void invoke(const Path &script, const Path &work, const Path &input, const Path &output,
            const Path &sdk, int timeout, const Path &log);
} // namespace vulcomponent::detail
