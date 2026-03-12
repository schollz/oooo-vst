#pragma once

#include <cstdint>

#include "oooo/CommonTypes.h"
#include "oooo/Result.h"

namespace oooo {

enum class RecordMode : std::uint8_t {
    RecordOnce = 0,
    RecordOpen = 1
};

struct RecordingFrameDecision {
    RecordState recordState = RecordState::RecordingStopped;
    ControlValue effectiveBufferKeepGain = 1.0;
    ControlValue effectiveInputWriteGain = 0.0;
    bool boundaryCapturedThisFrame = false;
    bool postRollIsPrepend = false;
    std::uint64_t boundarySampleIndex = 0;
};

class RecordingStateMachine final {
public:
    explicit RecordingStateMachine(Seconds sampleRate = 48000.0) noexcept;

    Status setSampleRate(Seconds sampleRate) noexcept;
    void setRecordMode(RecordMode mode) noexcept;
    void setRecordEnabled(bool enabled) noexcept;
    void setPostRollDurationSeconds(Seconds postRollDurationSeconds) noexcept;
    void setTargetInputWriteGain(ControlValue inputWriteGain) noexcept;
    void setTargetBufferKeepGain(ControlValue bufferKeepGain) noexcept;
    Status setRecordOnceSpanFrames(std::uint64_t recordOnceSpanFrames) noexcept;

    [[nodiscard]] Seconds sampleRate() const noexcept;
    [[nodiscard]] RecordMode recordMode() const noexcept;
    [[nodiscard]] bool recordEnabled() const noexcept;
    [[nodiscard]] Seconds postRollDurationSeconds() const noexcept;
    [[nodiscard]] ControlValue targetInputWriteGain() const noexcept;
    [[nodiscard]] ControlValue targetBufferKeepGain() const noexcept;
    [[nodiscard]] std::uint64_t recordOnceSpanFrames() const noexcept;
    [[nodiscard]] RecordState recordState() const noexcept;
    [[nodiscard]] std::uint64_t timelineSampleIndex() const noexcept;
    [[nodiscard]] bool hasBoundaryAnchor() const noexcept;
    [[nodiscard]] std::uint64_t boundaryAnchorSampleIndex() const noexcept;
    [[nodiscard]] bool boundaryAnchorIsPreRoll() const noexcept;
    [[nodiscard]] std::uint64_t postRollCapturedFrames() const noexcept;
    void notifyLoopWrappedWhileRecording() noexcept;

    RecordingFrameDecision processFrame(ControlValue playbackRate) noexcept;

private:
    enum class ActivePhase : std::uint8_t {
        StartFade = 0,
        Steady = 1
    };

    enum class StoppingPhase : std::uint8_t {
        PostRollHold = 0,
        EdgeFade = 1
    };

    void enterActiveState() noexcept;
    void beginStopping(ControlValue playbackRate) noexcept;
    void updateActiveProgress() noexcept;
    void updateStoppingProgress() noexcept;
    void computeActiveGains(RecordingFrameDecision& decision) const noexcept;
    void computeStoppingGains(RecordingFrameDecision& decision) const noexcept;
    [[nodiscard]] std::uint64_t calculatePostRollFrameCount() const noexcept;
    [[nodiscard]] static double equalPowerCrossfadeWeightOld(double t) noexcept;
    [[nodiscard]] static double equalPowerCrossfadeWeightNew(double t) noexcept;
    [[nodiscard]] static double fadeProgress(std::uint64_t frameIndex, std::uint64_t totalFrames) noexcept;

    Seconds sampleRate_ = 48000.0;
    RecordMode recordMode_ = RecordMode::RecordOpen;
    bool recordEnabled_ = false;
    Seconds postRollDurationSeconds_ = 0.0;
    ControlValue targetInputWriteGain_ = 1.0;
    ControlValue targetBufferKeepGain_ = 1.0;
    std::uint64_t recordOnceSpanFrames_ = 1;

    RecordState recordState_ = RecordState::RecordingStopped;
    std::uint64_t timelineSampleIndex_ = 0;
    std::uint64_t activeStartSampleIndex_ = 0;
    std::uint64_t edgeFadeFrames_ = 1;
    ActivePhase activePhase_ = ActivePhase::Steady;
    std::uint64_t activeFadeCapturedFrames_ = 0;
    ControlValue activeStartTargetBufferKeepGain_ = 1.0;
    ControlValue activeStartTargetInputWriteGain_ = 1.0;

    bool hasBoundaryAnchor_ = false;
    std::uint64_t boundarySampleIndex_ = 0;
    bool boundaryIsPreRoll_ = false;

    StoppingPhase stoppingPhase_ = StoppingPhase::PostRollHold;
    std::uint64_t postRollTargetFrames_ = 0;
    std::uint64_t postRollCapturedFrames_ = 0;
    std::uint64_t stoppingFadeCapturedFrames_ = 0;
    ControlValue stoppingStartBufferKeepGain_ = 1.0;
    ControlValue stoppingStartInputWriteGain_ = 1.0;
};

}  // namespace oooo
