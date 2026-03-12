#include "oooo/VoiceRegistry.h"

#include <cmath>

namespace oooo {

VoiceRegistry::VoiceRegistry(std::uint32_t maxVoices)
    : entries_(maxVoices) {}

std::uint32_t VoiceRegistry::maxVoices() const noexcept {
    return static_cast<std::uint32_t>(entries_.size());
}

std::uint32_t VoiceRegistry::activeVoiceCount() const noexcept {
    return activeVoiceCount_;
}

Result<VoiceHandle> VoiceRegistry::createVoice() noexcept {
    if (activeVoiceCount_ >= entries_.size()) {
        return Result<VoiceHandle>::failure(StatusCode::CapacityExceeded);
    }

    for (std::uint32_t index = 0; index < entries_.size(); ++index) {
        Entry& entry = entries_[index];
        if (entry.active) {
            continue;
        }

        entry.active = true;
        entry.snapshot.reset();
        ++activeVoiceCount_;
        return Result<VoiceHandle>::success(VoiceHandle {VoiceId {index}, entry.generation});
    }

    return Result<VoiceHandle>::failure(StatusCode::CapacityExceeded);
}

Status VoiceRegistry::destroyVoice(VoiceHandle handle) noexcept {
    const Status validate = validateHandle(handle);
    if (!validate.ok()) {
        return validate;
    }

    Entry& entry = entries_[handle.voiceId.value];
    entry.active = false;
    entry.snapshot.reset();
    if (entry.generation == 0xFFFFFFFFu) {
        entry.generation = 1;
    } else {
        ++entry.generation;
    }

    --activeVoiceCount_;
    return makeStatus(StatusCode::Ok);
}

bool VoiceRegistry::isHandleActive(VoiceHandle handle) const noexcept {
    return validateHandle(handle).ok();
}

Result<VoiceHandle> VoiceRegistry::getHandleForVoiceId(VoiceId voiceId) const noexcept {
    if (!isVoiceIdInRange(voiceId)) {
        return Result<VoiceHandle>::failure(StatusCode::InvalidVoiceId);
    }

    const Entry& entry = entries_[voiceId.value];
    if (!entry.active) {
        return Result<VoiceHandle>::failure(StatusCode::InvalidVoiceId);
    }

    return Result<VoiceHandle>::success(VoiceHandle {voiceId, entry.generation});
}

Status VoiceRegistry::setSavedPosition(VoiceHandle handle,
                                       Seconds positionSeconds,
                                       std::uint64_t absoluteSampleTime) noexcept {
    const Status validate = validateHandle(handle);
    if (!validate.ok()) {
        return validate;
    }

    if (!std::isfinite(positionSeconds)) {
        return makeStatus(StatusCode::InvalidArgument);
    }

    entries_[handle.voiceId.value].snapshot.store(positionSeconds, absoluteSampleTime);
    return makeStatus(StatusCode::Ok);
}

Result<PositionSnapshot> VoiceRegistry::getSavedPosition(VoiceHandle handle) const noexcept {
    const Status validate = validateHandle(handle);
    if (!validate.ok()) {
        return Result<PositionSnapshot>::failure(validate.code);
    }

    return Result<PositionSnapshot>::success(entries_[handle.voiceId.value].snapshot.load());
}

Status VoiceRegistry::validateHandle(VoiceHandle handle) const noexcept {
    if (!handle.isValid() || !isVoiceIdInRange(handle.voiceId)) {
        return makeStatus(StatusCode::InvalidVoiceId);
    }

    const Entry& entry = entries_[handle.voiceId.value];
    if (!entry.active || entry.generation != handle.generation) {
        return makeStatus(StatusCode::InvalidVoiceId);
    }

    return makeStatus(StatusCode::Ok);
}

bool VoiceRegistry::isVoiceIdInRange(VoiceId voiceId) const noexcept {
    return voiceId.isValid() && voiceId.value < entries_.size();
}

}  // namespace oooo
