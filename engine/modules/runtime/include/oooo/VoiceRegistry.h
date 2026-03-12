#pragma once

#include <cstdint>
#include <vector>

#include "oooo/Result.h"
#include "oooo/RuntimeStatus.h"

namespace oooo {

class VoiceRegistry final {
public:
    explicit VoiceRegistry(std::uint32_t maxVoices);

    [[nodiscard]] std::uint32_t maxVoices() const noexcept;
    [[nodiscard]] std::uint32_t activeVoiceCount() const noexcept;

    [[nodiscard]] Result<VoiceHandle> createVoice() noexcept;
    Status destroyVoice(VoiceHandle handle) noexcept;

    [[nodiscard]] bool isHandleActive(VoiceHandle handle) const noexcept;
    [[nodiscard]] Result<VoiceHandle> getHandleForVoiceId(VoiceId voiceId) const noexcept;

    Status setSavedPosition(VoiceHandle handle,
                            Seconds positionSeconds,
                            std::uint64_t absoluteSampleTime) noexcept;
    [[nodiscard]] Result<PositionSnapshot> getSavedPosition(VoiceHandle handle) const noexcept;

private:
    struct Entry {
        bool active = false;
        std::uint32_t generation = 1;
        AtomicPositionSnapshot snapshot {};
    };

    [[nodiscard]] Status validateHandle(VoiceHandle handle) const noexcept;
    [[nodiscard]] bool isVoiceIdInRange(VoiceId voiceId) const noexcept;

    std::vector<Entry> entries_ {};
    std::uint32_t activeVoiceCount_ = 0;
};

}  // namespace oooo
