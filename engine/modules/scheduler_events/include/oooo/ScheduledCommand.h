#pragma once

#include <cstdint>
#include <type_traits>

#include "oooo/CommonTypes.h"

namespace oooo {

struct AtomicCutPayload {
    double targetPositionSeconds = 0.0;
    double newHeadPlaybackRate = 1.0;
};

struct LoopBoundariesPayload {
    double startSeconds = 0.0;
    double endSeconds = 0.0;
};

struct ScheduledCommand {
    CommandType commandType = CommandType::NoOp;
    VoiceId voiceId {};
    std::uint64_t targetSampleTime = 0;
    std::uint64_t insertionOrder = 0;
    double commandValue = 0.0;
    AtomicCutPayload cutPayload {};
    LoopBoundariesPayload loopBoundariesPayload {};
};

static_assert(std::is_standard_layout_v<ScheduledCommand>, "ScheduledCommand must be standard layout");
static_assert(std::is_trivially_copyable_v<ScheduledCommand>, "ScheduledCommand must be trivially copyable");

}  // namespace oooo
