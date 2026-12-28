#pragma once

#include "errormsg.hpp"
#include "diagnostic.hpp"
#include <cstdint>
#include <filesystem>

struct VulConcreteProject;
struct VulEmissionProject;
struct PipelineTimingConfig;

namespace vulir {

// Options shared by the command-line and in-process output sinks.
struct EmitOptions {
    string library = "vullib";
    string program = "Main";
    string trace_file, trace_line, break_file, break_line;
    uint64_t break_cycles = 64;
    bool journal = false, release = false;
    bool circt = false, test_driver = false;
    unsigned processes = 1;
    std::ostream *events = nullptr;
};

inline std::filesystem::path outputPath(const std::filesystem::path &root,
                                        const std::filesystem::path &relative) {
    if (relative.empty() || relative.has_root_path() || relative.filename().empty() ||
        relative.filename() == "." || relative.string().find('\0') != string::npos)
        raiseDiagnostic(failure(ErrorCode::IR_IO, "Expected relative output file: " + relative.string()));
    for (const auto &part : relative)
        if (part == "..") raiseDiagnostic(failure(ErrorCode::IR_IO, "Output path escapes project: " + relative.string()));
    return root / relative;
}

void emitSim(const VulEmissionProject &, const std::filesystem::path &, const EmitOptions &);
void emitRtl(const VulEmissionProject &, const std::filesystem::path &, const EmitOptions &, const PipelineTimingConfig &);
void validateRtlDriver(const VulConcreteProject &, const EmitOptions &);

} // namespace vulir
