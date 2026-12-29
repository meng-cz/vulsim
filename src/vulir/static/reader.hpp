#pragma once

#include "model.hpp"
#include "vulir/target.hpp"

#include <filesystem>
#include <memory>

namespace vulir {
namespace statics { struct SnapshotBuilder; }

// Owns an immutable decoded model and all of its input bytes. No files are
// reopened on access or save. Disk-loaded snapshots retain the original wire
// representation because changing Code encodings would change the digest.
class StaticSnapshot {
    struct Data;
    std::shared_ptr<const Data> data_;
    explicit StaticSnapshot(std::shared_ptr<const Data> data) : data_(std::move(data)) {}
    friend struct statics::SnapshotBuilder;
    friend void saveStatic(const StaticSnapshot &, const std::filesystem::path &);

public:
    const std::string &id() const;
    const vulcomponent::BuildTarget &target() const;
    const StaticProject &project() const;
    const statics::Blobs &blobs() const;
};

StaticSnapshot loadStatic(const std::filesystem::path &root);
void saveStatic(const StaticSnapshot &, const std::filesystem::path &destination);
} // namespace vulir
