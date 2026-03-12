#include "oooo/RecordingStateMachine.h"

#include <algorithm>
#include <cmath>

#include "oooo/ParameterRanges.h"
#include "oooo/RecordingConstants.h"

namespace oooo {

namespace {

constexpr double kHalfPi = 1.57079632679489661923;

}  // namespace

RecordingStateMachine::RecordingStateMachine(Seconds sampleRate) noexcept {
    (void)setSampleRate(sampleRate);
}

Status RecordingStateMachine::setSampleRate(Seconds sampleRate) noexcept {
    if (!(sampleRate > 0.0)) {
        return Status {StatusCode::InvalidArgument};
    }
    sampleRate_ = sampleRate;
    edgeFadeFrames_ = secondsToFramesRoundedMin1(kRecordingEdgeCrossfadeSeconds, sampleRate_);
    return Status::okStatus();
}

void RecordingStateMachine::setRecordMode(RecordMode mode) noexcept {
    recordMode_ = mode;
}

void RecordingStateMachine::setRecordEnabled(bool enabled) noexcept {
    recordEnabled_ = enabled;
}

void RecordingStateMachine::setPostRollDurationSeconds(Seconds postRollDurationSeconds) noexcept {
    postRollDurationSeconds_ = clampPostRollDurationSeconds(postRollDurationSeconds);
}

void RecordingStateMachine::setTargetInputWriteGain(ControlValue inputWriteGain) noexcept {
    targetInputWriteGain_ = clampGainControl(inputWriteGain);
}

void RecordingStateMachine::setTargetBufferKeepGain(ControlValue bufferKeepGain) noexcept {
    targetBufferKeepGain_ = clampGainControl(bufferKeepGain);
}

Status RecordingStateMachine::setRecordOnceSpanFrames(std::uint64_t recordOnceSpanFrames) noexcept {
    if (recordOnceSpanFrames == 0) {
        return Status {StatusCode::InvalidArgument};
    }
    recordOnceSpanFrames_ = recordOnceSpanFrames;
    return Status::okStatus();
}

Seconds RecordingStateMachine::sampleRate() const noexcept {
    return sampleRate_;
}

RecordMode RecordingStateMachine::recordMode() const noexcept {
    return recordMode_;
}

bool RecordingStateMachine::recordEnabled() const noexcept {
    return recordEnabled_;
}

Seconds RecordingStateMachine::postRollDurationSeconds() const noexcept {
    return postRollDurationSeconds_;
}

ControlValue RecordingStateMachine::targetInputWriteGain() const noexcept {
    return targetInputWriteGain_;
}

ControlValue RecordingStateMachine::targetBufferKeepGain() const noexcept {
    return targetBufferKeepGain_;
}

std::uint64_t RecordingStateMachine::recordOnceSpanFrames() const noexcept {
    return recordOnceSpanFrames_;
}

RecordState RecordingStateMachine::recordState() const noexcept {
    return recordState_;
}

std::uint64_t RecordingStateMachine::timelineSampleIndex() const noexcept {
    return timelineSampleIndex_;
}

bool RecordingStateMachine::hasBoundaryAnchor() const noexcept {
    return hasBoundaryAnchor_;
}

std::uint64_t RecordingStateMachine::boundaryAnchorSampleIndex() const noexcept {
    return boundarySampleIndex_;
}

bool RecordingStateMachine::boundaryAnchorIsPreRoll() const noexcept {
    return boundaryIsPreRoll_;
}

std::uint64_t RecordingStateMachine::postRollCapturedFrames() const noexcept {
    return postRollCapturedFrames_;
}

void RecordingStateMachine::notifyLoopWrappedWhileRecording() noexcept {
    if (recordState_ == RecordState::RecordingActive && activePhase_ == ActivePhase::StartFade) {
        activePhase_ = ActivePhase::Steady;
        activeFadeCapturedFrames_ = edgeFadeFrames_;
    }
}

RecordingFrameDecision RecordingStateMachine::processFrame(ControlValue playbackRate) noexcept {
    RecordingFrameDecision decision {};

    if (recordState_ == RecordState::RecordingStopped && recordEnabled_) {
        enterActiveState();
    }

    if (recordState_ == RecordState::RecordingActive) {
        const bool shouldAutoStop = recordMode_ == RecordMode::RecordOnce
            && (timelineSampleIndex_ - activeStartSampleIndex_) >= recordOnceSpanFrames_;
        if (!recordEnabled_ || shouldAutoStop) {
            if (shouldAutoStop) {
                recordEnabled_ = false;
            }
            beginStopping(playbackRate);
            decision.boundaryCapturedThisFrame = true;
            decision.boundarySampleIndex = boundarySampleIndex_;
            decision.postRollIsPrepend = boundaryIsPreRoll_;
        }
    }

    decision.recordState = recordState_;

    switch (recordState_) {
        case RecordState::RecordingStopped:
            decision.effectiveBufferKeepGain = 1.0;
            decision.effectiveInputWriteGain = 0.0;
            break;
        case RecordState::RecordingActive:
            computeActiveGains(decision);
            break;
        case RecordState::RecordingStopping:
            computeStoppingGains(decision);
            break;
    }

    updateActiveProgress();
    updateStoppingProgress();
    ++timelineSampleIndex_;
    return decision;
}

void RecordingStateMachine::enterActiveState() noexcept {
    recordState_ = RecordState::RecordingActive;
    activeStartSampleIndex_ = timelineSampleIndex_;
    activePhase_ = ActivePhase::StartFade;
    activeFadeCapturedFrames_ = 0;
    activeStartTargetBufferKeepGain_ = targetBufferKeepGain_;
    activeStartTargetInputWriteGain_ = targetInputWriteGain_;
}

void RecordingStateMachine::beginStopping(ControlValue playbackRate) noexcept {
    if (recordState_ == RecordState::RecordingStopping) {
        return;
    }

    recordState_ = RecordState::RecordingStopping;
    hasBoundaryAnchor_ = true;
    boundarySampleIndex_ = timelineSampleIndex_;
    boundaryIsPreRoll_ = playbackRate < 0.0;

    postRollCapturedFrames_ = 0;
    postRollTargetFrames_ = calculatePostRollFrameCount();
    stoppingPhase_ = StoppingPhase::PostRollHold;
    stoppingFadeCapturedFrames_ = 0;
    stoppingStartBufferKeepGain_ = targetBufferKeepGain_;
    stoppingStartInputWriteGain_ = targetInputWriteGain_;
}

void RecordingStateMachine::updateActiveProgress() noexcept {
    if (recordState_ != RecordState::RecordingActive || activePhase_ != ActivePhase::StartFade) {
        return;
    }
    ++activeFadeCapturedFrames_;
    if (activeFadeCapturedFrames_ >= edgeFadeFrames_) {
        activePhase_ = ActivePhase::Steady;
    }
}

void RecordingStateMachine::updateStoppingProgress() noexcept {
    if (recordState_ != RecordState::RecordingStopping) {
        return;
    }

    if (stoppingPhase_ == StoppingPhase::PostRollHold) {
        ++postRollCapturedFrames_;
        if (postRollCapturedFrames_ >= postRollTargetFrames_) {
            stoppingPhase_ = StoppingPhase::EdgeFade;
            stoppingFadeCapturedFrames_ = 0;
        }
        return;
    }

    ++stoppingFadeCapturedFrames_;
    if (stoppingFadeCapturedFrames_ >= edgeFadeFrames_) {
        recordState_ = RecordState::RecordingStopped;
    }
}

void RecordingStateMachine::computeActiveGains(RecordingFrameDecision& decision) const noexcept {
    if (activePhase_ != ActivePhase::StartFade) {
        decision.effectiveBufferKeepGain = targetBufferKeepGain_;
        decision.effectiveInputWriteGain = targetInputWriteGain_;
        return;
    }

    const double t = fadeProgress(activeFadeCapturedFrames_, edgeFadeFrames_);
    const double wOld = equalPowerCrossfadeWeightOld(t);
    const double wNew = equalPowerCrossfadeWeightNew(t);
    decision.effectiveBufferKeepGain = (wOld * 1.0) + (wNew * activeStartTargetBufferKeepGain_);
    decision.effectiveInputWriteGain = wNew * activeStartTargetInputWriteGain_;
}

void RecordingStateMachine::computeStoppingGains(RecordingFrameDecision& decision) const noexcept {
    if (stoppingPhase_ == StoppingPhase::PostRollHold) {
        decision.effectiveBufferKeepGain = stoppingStartBufferKeepGain_;
        decision.effectiveInputWriteGain = stoppingStartInputWriteGain_;
        return;
    }

    const double t = fadeProgress(stoppingFadeCapturedFrames_, edgeFadeFrames_);
    const double wOld = equalPowerCrossfadeWeightOld(t);
    const double wNew = equalPowerCrossfadeWeightNew(t);
    decision.effectiveBufferKeepGain = (wOld * stoppingStartBufferKeepGain_) + (wNew * 1.0);
    decision.effectiveInputWriteGain = wOld * stoppingStartInputWriteGain_;
}

std::uint64_t RecordingStateMachine::calculatePostRollFrameCount() const noexcept {
    return secondsToFramesRoundedMin1(postRollDurationSeconds_, sampleRate_);
}

double RecordingStateMachine::equalPowerCrossfadeWeightOld(double t) noexcept {
    return std::cos(std::clamp(t, 0.0, 1.0) * kHalfPi);
}

double RecordingStateMachine::equalPowerCrossfadeWeightNew(double t) noexcept {
    return std::sin(std::clamp(t, 0.0, 1.0) * kHalfPi);
}

double RecordingStateMachine::fadeProgress(std::uint64_t frameIndex, std::uint64_t totalFrames) noexcept {
    if (totalFrames <= 1) {
        return 1.0;
    }
    const std::uint64_t denominator = totalFrames - 1;
    const std::uint64_t clampedIndex = std::min(frameIndex, denominator);
    return static_cast<double>(clampedIndex) / static_cast<double>(denominator);
}

}  // namespace oooo
