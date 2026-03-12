#pragma once

#include <atomic>
#include <cstdint>

#include "oooo/CommonTypes.h"
#include "oooo/Result.h"

namespace oooo {

struct VoiceHandle {
    VoiceId voiceId {};
    std::uint32_t generation = 0;

    [[nodiscard]] constexpr bool isValid() const noexcept {
        return voiceId.isValid() && generation > 0;
    }
};

struct PositionSnapshot {
    Seconds positionSeconds = 0.0;
    std::uint64_t absoluteSampleTime = 0;
};

Status makeStatus(StatusCode code) noexcept;
const char* statusCodeToString(StatusCode code) noexcept;

class AtomicPositionSnapshot final {
public:
    void reset() noexcept;
    void store(Seconds positionSeconds, std::uint64_t absoluteSampleTime) noexcept;
    [[nodiscard]] PositionSnapshot load() const noexcept;

private:
    std::atomic<std::uint64_t> sequence_ {0};
    std::atomic<std::uint64_t> positionBits_ {0};
    std::atomic<std::uint64_t> sampleTime_ {0};
};

}  // namespace oooo
