#pragma once

#include "rtlzz.hpp"
#include <filesystem>

struct PipelineTimingConfig {
    std::filesystem::path source;
    rtlzz::PipelineDelayModel delays;
    double relaxation = 0.05;
};

PipelineTimingConfig loadPipelineConfig(const std::filesystem::path& path);
