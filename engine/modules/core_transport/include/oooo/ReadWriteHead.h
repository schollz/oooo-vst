#pragma once

#include <array>
#include <cstdint>

#include "oooo/CommonTypes.h"
#include "oooo/SubHead.h"

namespace oooo {

class ReadWriteHead final {
public:
    struct FrameResult {
        AudioSample outputLeft = 0.0;
        AudioSample outputRight = 0.0;
        bool wrapped = false;
    };
    struct TransportStateSnapshot {
        bool playbackRequested = true;
        bool playbackAudible = true;
        bool fullyStopped = false;
        double displayPhaseFrames = 0.0;
    };

    void reset(std::uint32_t bufferFrames,
               std::uint32_t loopStartFrame,
               std::uint32_t loopEndFrame,
               double sampleRate,
               double crossfadeTimeSeconds) noexcept;

    void setPlaybackEnabled(bool playbackEnabled) noexcept;
    void forceStopAtCurrentPhase() noexcept;
    void setLoopEnabled(bool loopEnabled) noexcept;
    void setPlaybackRate(double playbackRate) noexcept;
    void setCrossfadeTimeSeconds(double crossfadeTimeSeconds) noexcept;
    void setLoopRegion(std::uint32_t loopStartFrame, std::uint32_t loopEndFrame) noexcept;

    void cutToPositionAndRate(double targetPhaseFrames, double newHeadPlaybackRate) noexcept;

    [[nodiscard]] FrameResult processFrame(const AudioSample* bufferLeft,
                                           const AudioSample* bufferRight,
                                           std::uint32_t bufferFrames) noexcept;

    [[nodiscard]] double activeHeadPhase() const noexcept;
    [[nodiscard]] double inactiveHeadPhase() const noexcept;
    [[nodiscard]] double activeHeadRate() const noexcept;
    [[nodiscard]] double inactiveHeadRate() const noexcept;
    [[nodiscard]] HeadState activeHeadState() const noexcept;
    [[nodiscard]] HeadState inactiveHeadState() const noexcept;
    [[nodiscard]] TransportStateSnapshot transportStateSnapshot() const noexcept;

private:
    void reverseFadeOutToFadeIn(SubHead& head) noexcept;
    void beginFadeOutFromActive(SubHead& head) noexcept;
    void forceFadeOutIfNotStopped(SubHead& head) noexcept;
    void setHeadStopped(SubHead& head, double phaseFrames, double playbackRate, bool normalize) noexcept;
    void triggerBoundaryWrapCut() noexcept;
    void updateFadeIncrementFor(SubHead& head) noexcept;
    void finalizeStoppedHeads() noexcept;
    void normalizePhase(SubHead& head) const noexcept;
    [[nodiscard]] bool hasAnyActiveHead() const noexcept;
    void startFromStopped() noexcept;
    void applyLatchedStopPosition() noexcept;

    std::array<SubHead, 2> heads_ {};
    std::uint32_t activeIndex_ = 0;
    std::uint32_t inactiveIndex_ = 1;

    std::uint32_t bufferFrames_ = 0;
    std::uint32_t loopStartFrame_ = 0;
    std::uint32_t loopEndFrame_ = 0;
    double sampleRate_ = 48000.0;
    double crossfadeTimeSeconds_ = 0.01;

    // Transport invariant:
    // - playbackRequested_: caller intent (play/stop request)
    // - playbackEnabled_: audible transport activity (heads may still be fading)
    // Stopping sets playbackRequested_ = false immediately, then playbackEnabled_
    // becomes false only after both heads reach silence.
    bool playbackEnabled_ = true;
    bool playbackRequested_ = true;
    // Stop-position latch owned by transport. Captured at stop request time and
    // reported as display phase once stop is requested.
    bool hasLatchedStopPhase_ = false;
    double latchedStopPhaseFrames_ = 0.0;
    bool loopEnabled_ = true;
};

}  // namespace oooo
