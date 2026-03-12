#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "oooo/CommonTypes.h"

namespace oooo {

inline constexpr Seconds kRecordingEdgeCrossfadeSeconds = 0.01;
inline constexpr std::uint32_t kTransportWriteOffsetFrames = 8;

[[nodiscard]] inline std::uint64_t secondsToFramesRounded(Seconds seconds,
                                                           Seconds sampleRate) noexcept {
    if (!(seconds > 0.0) || !(sampleRate > 0.0)) {
        return 0;
    }
    return static_cast<std::uint64_t>(std::llround(seconds * sampleRate));
}

[[nodiscard]] inline std::uint64_t secondsToFramesRoundedMin1(Seconds seconds,
                                                               Seconds sampleRate) noexcept {
    return std::max<std::uint64_t>(1, secondsToFramesRounded(seconds, sampleRate));
}

}  // namespace oooo
