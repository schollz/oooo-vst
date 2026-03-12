#pragma once

#include <cstdint>
#include <type_traits>

#include "oooo/CommonTypes.h"

namespace oooo {

struct EventRecord {
    EventType eventType = EventType::LoopWrapped;
    VoiceId voiceId {};
    std::uint32_t sampleOffsetInBlock = 0;
    std::uint64_t absoluteSampleTime = 0;
};

static_assert(std::is_standard_layout_v<EventRecord>, "EventRecord must be standard layout");
static_assert(std::is_trivially_copyable_v<EventRecord>, "EventRecord must be trivially copyable");

}  // namespace oooo
