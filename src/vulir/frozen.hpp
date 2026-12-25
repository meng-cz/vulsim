#pragma once
#include "snapshot.hpp"

namespace vulir {
struct FrozenBuild::State {
    std::shared_ptr<const std::filesystem::path> root;
    BuildOptions options;
    Analysis analysis;
    string snapshotId;
    ComponentActivity activity;
};
}
