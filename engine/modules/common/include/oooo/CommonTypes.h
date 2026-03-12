#pragma once

#include <cstdint>

namespace oooo {

using AudioSample = double;
using PhaseValue = double;
using ControlValue = double;
using Seconds = double;

struct VoiceId {
    std::uint32_t value {kInvalidValue};

    static constexpr std::uint32_t kInvalidValue = 0xFFFFFFFFu;

    constexpr VoiceId() = default;
    explicit constexpr VoiceId(std::uint32_t rawValue) : value(rawValue) {}

    [[nodiscard]] constexpr bool isValid() const { return value != kInvalidValue; }

    friend constexpr bool operator==(VoiceId lhs, VoiceId rhs) { return lhs.value == rhs.value; }
    friend constexpr bool operator!=(VoiceId lhs, VoiceId rhs) { return !(lhs == rhs); }
    friend constexpr bool operator<(VoiceId lhs, VoiceId rhs) { return lhs.value < rhs.value; }
};

enum class EventType : std::uint8_t {
    LoopWrapped = 0,
    LoopBoundariesChanged = 1,
    RecordingStoppingEntered = 2,
    RecordingStoppedEntered = 3,
    RecordModeTransition = 4,
    QueueOverflow = 5
};

enum class RecordState : std::uint8_t {
    RecordingStopped = 0,
    RecordingActive = 1,
    RecordingStopping = 2
};

enum class HeadState : std::uint8_t {
    Stopped = 0,
    FadeIn = 1,
    Playing = 2,
    FadeOut = 3
};

enum class CommandType : std::uint8_t {
    NoOp = 0,
    SetRecordEnabled = 1,
    SetPlaybackEnabled = 2,
    CutToPositionAndRate = 3,
    ExtendLoop = 4,
    CopyLoop = 5,
    SetLoopBoundaries = 6
};

}  // namespace oooo
