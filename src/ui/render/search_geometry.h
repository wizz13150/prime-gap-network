#pragma once

#include <array>
#include <cstddef>
#include <optional>

struct FrontierShiftBand {
    int from;
    int to;
    const char* label;
};

inline constexpr std::array<FrontierShiftBand, 5> FrontierShiftBands{{
    {25, 511, "SHIFT 25 TO SHIFT 511"},
    {512, 1023, "SHIFT 512 TO SHIFT 1023"},
    {1024, 2047, "SHIFT 1024 TO SHIFT 2047"},
    {2048, 4095, "SHIFT 2048 TO SHIFT 4095"},
    {4096, 16384, "SHIFT 4096 TO SHIFT 16384"},
}};

