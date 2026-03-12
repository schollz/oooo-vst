#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "oooo/CommonTypes.h"
#include "oooo/Result.h"

namespace oooo {

class RoutingMatrix final {
public:
    struct StereoGain {
        ControlValue left = 0.0;
        ControlValue right = 0.0;
    };

    static constexpr std::size_t kPendingUpdateCapacity = 4096;

    explicit RoutingMatrix(std::uint32_t maxVoices);

    [[nodiscard]] std::uint32_t maxVoices() const noexcept;
    [[nodiscard]] bool selfRoutingEnabled() const noexcept;

    Status setSelfRoutingEnabled(bool enabled) noexcept;

    Status setMainInputGain(VoiceId destinationVoice, ControlValue leftGain, ControlValue rightGain) noexcept;
    Result<StereoGain> getMainInputGain(VoiceId destinationVoice) const noexcept;
    Status clearMainInputGains() noexcept;

    Status setLoopRouteGain(VoiceId destinationVoice,
                            VoiceId sourceVoice,
                            ControlValue leftGain,
                            ControlValue rightGain) noexcept;
    Result<StereoGain> getLoopRouteGain(VoiceId destinationVoice, VoiceId sourceVoice) const noexcept;
    Status clearLoopRouteGains() noexcept;
    Status clearAllGains() noexcept;

    Status scheduleMainInputGainChange(VoiceId destinationVoice,
                                       std::uint64_t targetSampleTime,
                                       ControlValue leftGain,
                                       ControlValue rightGain) noexcept;

    Status scheduleLoopRouteGainChange(VoiceId destinationVoice,
                                       VoiceId sourceVoice,
                                       std::uint64_t targetSampleTime,
                                       ControlValue leftGain,
                                       ControlValue rightGain) noexcept;

    Status clearScheduledUpdates() noexcept;

    Status processBlock(std::uint64_t blockStartSampleTime,
                        std::uint32_t numFrames,
                        const AudioSample* mainInputLeft,
                        const AudioSample* mainInputRight,
                        const AudioSample* const* sourceOutputLeftByVoice,
                        const AudioSample* const* sourceOutputRightByVoice,
                        AudioSample* const* destinationRecordInputLeftByVoice,
                        AudioSample* const* destinationRecordInputRightByVoice,
                        const std::uint32_t* activeVoiceIndices = nullptr,
                        std::uint32_t activeVoiceCount = 0) noexcept;

    void saveDelayedSources(const AudioSample* const* sourceOutputLeftByVoice,
                            const AudioSample* const* sourceOutputRightByVoice,
                            std::uint32_t numFrames) noexcept;

private:
    enum class UpdateType : std::uint8_t {
        MainInputGain = 0,
        LoopRouteGain = 1
    };

    struct PendingUpdate {
        UpdateType type = UpdateType::MainInputGain;
        VoiceId destinationVoice {};
        VoiceId sourceVoice {};
        std::uint64_t targetSampleTime = 0;
        StereoGain gain {};
        std::uint64_t insertionOrder = 0;
    };

    [[nodiscard]] bool isValidVoice(VoiceId voice) const noexcept;
    [[nodiscard]] std::size_t routeIndex(VoiceId destinationVoice, VoiceId sourceVoice) const noexcept;
    [[nodiscard]] Status validateProcessPointers(const AudioSample* mainInputLeft,
                                                 const AudioSample* mainInputRight,
                                                 const AudioSample* const* sourceOutputLeftByVoice,
                                                 const AudioSample* const* sourceOutputRightByVoice,
                                                 AudioSample* const* destinationRecordInputLeftByVoice,
                                                 AudioSample* const* destinationRecordInputRightByVoice) const noexcept;
    void ingestAndSortUpdates() noexcept;
    void applyUpdatesAtSampleTime(std::uint64_t sampleTime) noexcept;
    Status enqueueUpdate(const PendingUpdate& update) noexcept;

    std::uint32_t maxVoices_ = 0;
    bool selfRoutingEnabled_ = false;
    std::vector<StereoGain> mainInputGains_ {};
    std::vector<StereoGain> routeGains_ {};
    std::vector<AudioSample> delayedSourceLeft_ {};
    std::vector<AudioSample> delayedSourceRight_ {};
    std::uint32_t previousSourceFrameCount_ = 0;

    std::array<PendingUpdate, kPendingUpdateCapacity> pendingUpdates_ {};
    std::size_t pendingUpdateCount_ = 0;
    std::size_t nextPendingUpdateIndex_ = 0;
    std::atomic<std::uint64_t> nextInsertionOrder_ {0};
};

}  // namespace oooo
