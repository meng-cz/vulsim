#pragma once

#include "convert.hpp"
#include <cstdint>
#include <iosfwd>

namespace vulcpp::detail {
// Device and inode also identify hard links to the same source.
using FileIdentity = std::pair<std::uintmax_t, std::uintmax_t>;
FileIdentity identity(const std::filesystem::path &);

struct ModuleFiles {
    std::vector<std::filesystem::path> sources;
    std::filesystem::path legacy; // Migration hint when no .vul exists.
};

// Each build copies an unpopulated index. A lookup never reads unused modules.
struct Sources {
    using Index = std::map<std::string, ModuleFiles>;
    std::filesystem::path project_dir, top;
    Search imports;
    std::optional<Index> index;

    const Index &files();
    std::optional<std::filesystem::path> find(const std::string &name);
};

void appendHeaders(vulir::Design &, const std::vector<std::filesystem::path> &headers,
                   const std::vector<std::string> &extra_headers);
Sources readEntry(vulir::Design &, const std::string &project_dir, const std::string &top_file_path,
                  const std::string &main_file_path, Search imports, std::ostream *warnings = nullptr);
} // namespace vulcpp::detail
