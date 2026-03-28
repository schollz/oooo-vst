#include "oooo/Voice.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <limits>

#include "oooo/RecordingConstants.h"
#include "oooo/SubHead.h"

namespace oooo {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kSqrtHalf = 0.7071067811865476;
constexpr double kMinPostFilterCutoffHz = 10.0;
constexpr double kMaxPostFilterQ = 10.0;
constexpr double kMinPostFilterQ = 0.1;
// Loop volume UI supports up to +12 dB, so post output gain must allow > 1.0 linear.
constexpr double kMaxPostOutputGain = 3.9810717055349722;  // +12 dB
constexpr double kHeadDebugIntervalSeconds = 0.25;
constexpr int kMidiRootNote = 60;
constexpr double kSemitonesPerOctave = 12.0;
constexpr double kDefaultPostHpfCutoffHz = 10.0;
constexpr double kDefaultPostLpfCutoffHz = 18000.0;
constexpr double kPostFilterBypassEpsilon = 1.0e-9;
constexpr double kTapeStopMinFactor = 1.0 / 128.0;
constexpr double kTapeStopMaxFactor = 1.0;
bool isHeadDebugLoggingEnabled() noexcept {
    static const bool enabled = []() {
        const char* env = std::getenv("OOOO_DEBUG_HEADS");
        return env != nullptr && env[0] != '\0' && env[0] != '0';
    }();
    return enabled;
}

const char* headStateName(HeadState state) noexcept {
    switch (state) {
        case HeadState::Stopped: return "Stopped";
        case HeadState::FadeIn: return "FadeIn";
        case HeadState::Playing: return "Playing";
        case HeadState::FadeOut: return "FadeOut";
    }
    return "Unknown";
}

double equalPowerFadeGain(double fadeValue) noexcept {
    const double t = std::clamp(fadeValue, 0.0, 1.0);
    const double s = t * t * (3.0 - (2.0 * t));
    return std::sin(s * (kPi * 0.5));
}

double easeInOutExpo01(double t) noexcept {
    const double clamped = std::clamp(t, 0.0, 1.0);
    return clamped * clamped * (3.0 - (2.0 * clamped));
}

}  // namespace

Voice::Voice() {
    playbackRateSmoother_.reset(1.0);
    bufferKeepGainSmoother_.reset(1.0);
    inputWriteGainSmoother_.reset(1.0);
    postOutputGainSmoother_.reset(1.0);
    postPanSmoother_.reset(0.0);
    sendBus1Smoother_.reset(0.0);
    sendBus2Smoother_.reset(0.0);
    sendBus3Smoother_.reset(0.0);
    activeNoteIndices_.reserve(noteHeads_.size());
    noteHeadActiveIndexByMidi_.fill(-1);
    resetTapeStopRamp(1.0);
    setNotePlaybackParams(notePlaybackParams_);
}

Status Voice::initialize(const Configuration& config) noexcept {
    if (config.bufferLeft == nullptr || config.bufferRight == nullptr || config.bufferFrames == 0
        || !(config.sampleRate > 0.0)) {
        return Status {StatusCode::InvalidArgument};
    }
    if (config.loopEndFrame <= config.loopStartFrame || config.loopEndFrame > config.bufferFrames) {
        return Status {StatusCode::InvalidArgument};
    }

    sampleRate_ = config.sampleRate;
    bufferLeft_ = config.bufferLeft;
    bufferRight_ = config.bufferRight;
    bufferFrames_ = config.bufferFrames;
    loopStartFrame_ = config.loopStartFrame;
    loopEndFrame_ = config.loopEndFrame;
    recordedStartFrame_ = config.loopStartFrame;
    recordedEndFrame_ = config.loopEndFrame;
    hasRecordedReferenceSpan_ = false;
    recordedReferenceStartFrame_ = config.loopStartFrame;
    recordedReferenceEndFrame_ = config.loopEndFrame;
    hasRecordedWrite_ = false;
    resetStoppingWriteState(config.loopEndFrame);
    resetRecordSessionPostProcessTracking();
    if (wrapCount_ == nullptr) {
        wrapCount_ = std::make_unique<std::atomic<std::uint64_t>>(0);
    }
    wrapCount_->store(0, std::memory_order_relaxed);
    nextDebugHeadLogSampleTime_ = 0;
    voiceId_ = config.voiceId;
    noteStartRandomState_ = 0x9E3779B9u ^ (voiceId_.value * 747796405u);
    if (noteStartRandomState_ == 0u) {
        noteStartRandomState_ = 1u;
    }

    transport_.initialize(sampleRate_,
                          bufferLeft_,
                          bufferRight_,
                          bufferFrames_,
                          config.loopStartFrame,
                          config.loopEndFrame,
                          clampCrossfadeTimeSeconds(config.crossfadeTimeSeconds));
    noteWrapCrossfadeTimeSeconds_ = clampCrossfadeTimeSeconds(config.crossfadeTimeSeconds);

    const auto sampleRateStatus = recordingStateMachine_.setSampleRate(sampleRate_);
    if (!sampleRateStatus.ok()) {
        return sampleRateStatus;
    }

    playbackRateSmoother_.reset(1.0);
    playbackRateSmoother_.setRampSeconds(0.0, sampleRate_);
    userPlaybackRate_ = 1.0;
    basePlaybackRate_ = 1.0;
    noteResetElapsedSamples_ = 0;
    noteResetNextTriggerSamples_ = 0;
    resetTapeStopRamp(1.0);
    setNotePlaybackParams(notePlaybackParams_);
    if (playbackEnabled_) {
        resetNoteResetCounterOnPlaybackStart();
    }
    clearAllNoteHeads();
    hasLastNoteHeadPhase_ = false;
    lastNoteHeadPhaseFrames_ = static_cast<double>(loopStartFrame_);
    bufferKeepGainSmoother_.reset(1.0);
    bufferKeepGainSmoother_.setRampSeconds(0.0, sampleRate_);
    inputWriteGainSmoother_.reset(1.0);
    inputWriteGainSmoother_.setRampSeconds(0.0, sampleRate_);
    postOutputGainSmoother_.reset(1.0);
    postOutputGainSmoother_.setRampSeconds(0.0, sampleRate_);
    postPanSmoother_.reset(0.0);
    postPanSmoother_.setRampSeconds(0.0, sampleRate_);
    sendBus1Smoother_.reset(0.0);
    sendBus1Smoother_.setRampSeconds(0.0, sampleRate_);
    sendBus2Smoother_.reset(0.0);
    sendBus2Smoother_.setRampSeconds(0.0, sampleRate_);
    sendBus3Smoother_.reset(0.0);
    sendBus3Smoother_.setRampSeconds(0.0, sampleRate_);

    prepareStages(sampleRate_);
    // Voice-level playback mode is authoritative; ensure transport starts in
    // the same stopped/playing state instead of defaulting to playing.
    transport_.setPlaybackEnabled(playbackEnabled_);
    if (!playbackEnabled_) {
        transport_.forceStopAtCurrentPhase();
    }
    initialized_ = true;
    updateTransportMode();
    return Status::okStatus();
}

void Voice::setScheduler(Scheduler* scheduler) noexcept {
    scheduler_ = scheduler;
}

void Voice::setTimelineStartSample(std::uint64_t absoluteSampleTime) noexcept {
    absoluteSampleTime_ = absoluteSampleTime;
}

void Voice::setPlaybackEnabled(bool enabled) noexcept {
    const bool changed = playbackEnabled_ != enabled;
    const bool wasEnabled = playbackEnabled_;
    if (isHeadDebugLoggingEnabled()) {
        std::fprintf(stderr,
                     "[HEADDBG_CMD voice=%u t=%.3fs setPlaybackEnabled(%d) prev=%d\n",
                     voiceId_.value,
                     sampleRate_ > 0.0 ? (static_cast<double>(absoluteSampleTime_) / sampleRate_) : 0.0,
                     enabled ? 1 : 0,
                     playbackEnabled_ ? 1 : 0);
    }
    playbackEnabled_ = enabled;
    transport_.setPlaybackEnabled(enabled);
    if (changed) {
        if (!wasEnabled && enabled) {
            resetNoteResetCounterOnPlaybackStart();
        }
        if (!wasEnabled && enabled && tapeStopModeIncludesStart()) {
            startTapeStopRamp(kTapeStopMinFactor, kTapeStopMaxFactor);
        } else if (wasEnabled && !enabled && tapeStopModeIncludesStop()) {
            startTapeStopRamp(tapeStopFactor_, kTapeStopMinFactor);
        }
    }
    updateTransportMode();
    if (changed) {
        pendingRecordModeTransitionEvent_ = true;
    }
}

void Voice::setRecordEnabled(bool enabled) noexcept {
    const bool changed = recordEnabled_ != enabled;
    if (isHeadDebugLoggingEnabled()) {
        std::fprintf(stderr,
                     "[HEADDBG_CMD voice=%u t=%.3fs setRecordEnabled(%d) prev=%d state=%d\n",
                     voiceId_.value,
                     sampleRate_ > 0.0 ? (static_cast<double>(absoluteSampleTime_) / sampleRate_) : 0.0,
                     enabled ? 1 : 0,
                     recordEnabled_ ? 1 : 0,
                     static_cast<int>(recordingStateMachine_.recordState()));
    }
    recordEnabled_ = enabled;
    recordingStateMachine_.setRecordEnabled(enabled);
    if (enabled && changed) {
        resetRecordSessionPostProcessTracking();
    }
    updateTransportMode();
    if (changed) {
        pendingRecordModeTransitionEvent_ = true;
    }
}

void Voice::setLoopEnabled(bool enabled) noexcept {
    transport_.setLoopEnabled(enabled);
}

bool Voice::isPlaybackEnabled() const noexcept {
    return playbackEnabled_;
}

bool Voice::isRecordEnabled() const noexcept {
    return recordEnabled_;
}

void Voice::setPlaybackRate(double playbackRate) noexcept {
    userPlaybackRate_ = clampPlaybackRate(playbackRate);
    playbackRateSmoother_.setTarget(effectiveLoopPlaybackRate());
}

void Voice::setBasePlaybackRate(double basePlaybackRate) noexcept {
    basePlaybackRate_ = basePlaybackRate > 0.0 ? basePlaybackRate : 1.0;
    playbackRateSmoother_.setTarget(effectiveLoopPlaybackRate());
}

double Voice::basePlaybackRate() const noexcept {
    return basePlaybackRate_;
}

void Voice::setTapeStopMode(TapeStopMode mode) noexcept {
    tapeStopMode_ = mode;
    if (tapeStopMode_ == TapeStopMode::Off) {
        resetTapeStopRamp(1.0);
    }
}

void Voice::setNotePlaybackParams(const NotePlaybackParams& params) noexcept {
    const std::uint64_t previousResetIntervalSamples = noteResetIntervalSamples();
    notePlaybackParams_.adsr.attackSeconds = clampNoteAdsrSeconds(params.adsr.attackSeconds);
    notePlaybackParams_.adsr.decaySeconds = clampNoteAdsrSeconds(params.adsr.decaySeconds);
    notePlaybackParams_.adsr.sustainLevel = clampNoteAdsrSustain(params.adsr.sustainLevel);
    notePlaybackParams_.adsr.releaseSeconds = clampNoteAdsrSeconds(params.adsr.releaseSeconds);
    notePlaybackParams_.startMode = params.startMode;
    notePlaybackParams_.noteStartPercent = clampNoteStartPercent(params.noteStartPercent);
    notePlaybackParams_.resetEverySeconds = clampNoteResetEverySeconds(params.resetEverySeconds);
    notePlaybackParams_.resetToPercent = clampNoteResetToPercent(params.resetToPercent);

    if (playbackEnabled_ && previousResetIntervalSamples != noteResetIntervalSamples()) {
        recomputeNoteResetNextTriggerFromElapsed();
    }
}

Voice::NotePlaybackParams Voice::notePlaybackParams() const noexcept {
    return notePlaybackParams_;
}

Status Voice::noteOn(std::uint8_t midiNote, std::uint8_t velocity) noexcept {
    (void)velocity;
    if (!initialized_) {
        return Status {StatusCode::InvalidState};
    }
    if (midiNote >= noteHeads_.size()) {
        return Status {StatusCode::InvalidArgument};
    }

    NoteHead& head = noteHeads_[midiNote];
    if (!head.active) {
        deactivate(head);
        activateNoteHead(midiNote);
        const double semitoneOffset = static_cast<double>(static_cast<int>(midiNote) - kMidiRootNote);
        head.noteMultiplier = std::pow(2.0, semitoneOffset / kSemitonesPerOctave);
        const double baseStartPhase = startPhaseForMode(activeHeadPlaybackRate());
        const double loopLengthFrames = static_cast<double>(loopEndFrame_ - loopStartFrame_);
        const double randomPercent = randomPercentUpTo(notePlaybackParams_.noteStartPercent);
        const double randomOffsetFrames = (randomPercent / 100.0) * loopLengthFrames;
        head.phaseFrames = wrapToLoopRange(baseStartPhase + randomOffsetFrames);
    }
    beginAttack(head);
    return Status::okStatus();
}

Status Voice::noteOff(std::uint8_t midiNote) noexcept {
    if (!initialized_) {
        return Status {StatusCode::InvalidState};
    }
    if (midiNote >= noteHeads_.size()) {
        return Status {StatusCode::InvalidArgument};
    }

    NoteHead& head = noteHeads_[midiNote];
    if (!head.active || head.stage == NoteEnvelopeStage::Release || head.stage == NoteEnvelopeStage::Inactive) {
        return Status::okStatus();
    }

    beginRelease(head);
    return Status::okStatus();
}

void Voice::setBufferKeepGain(double bufferKeepGain) noexcept {
    bufferKeepGainSmoother_.setTarget(clampGainControl(bufferKeepGain));
}

void Voice::setInputWriteGain(double inputWriteGain) noexcept {
    inputWriteGainSmoother_.setTarget(clampGainControl(inputWriteGain));
}

void Voice::setPlaybackRateSlewTime(Seconds slewTimeSeconds) noexcept {
    playbackRateSmoother_.setRampSeconds(slewTimeSeconds, sampleRate_);
}

void Voice::setBufferKeepGainSlewTime(Seconds slewTimeSeconds) noexcept {
    bufferKeepGainSmoother_.setRampSeconds(slewTimeSeconds, sampleRate_);
}

void Voice::setInputWriteGainSlewTime(Seconds slewTimeSeconds) noexcept {
    inputWriteGainSmoother_.setRampSeconds(slewTimeSeconds, sampleRate_);
}

void Voice::setCrossfadeTimeSeconds(Seconds crossfadeTimeSeconds) noexcept {
    noteWrapCrossfadeTimeSeconds_ = clampCrossfadeTimeSeconds(crossfadeTimeSeconds);
    transport_.setCrossfadeTimeSeconds(noteWrapCrossfadeTimeSeconds_);
}

void Voice::setPostRollDurationSeconds(Seconds postRollDurationSeconds) noexcept {
    recordingStateMachine_.setPostRollDurationSeconds(clampPostRollDurationSeconds(postRollDurationSeconds));
}

void Voice::setPostOutputGainSlewTime(Seconds slewTimeSeconds) noexcept {
    postOutputGainSmoother_.setRampSeconds(slewTimeSeconds, sampleRate_);
}

void Voice::setPostPanSlewTime(Seconds slewTimeSeconds) noexcept {
    postPanSmoother_.setRampSeconds(slewTimeSeconds, sampleRate_);
}

void Voice::setFilterControlSlewTime(Seconds slewTimeSeconds) noexcept {
    preFilter_.setControlSlewTime(slewTimeSeconds);
    postFilter_.setControlSlewTime(slewTimeSeconds);
}

void Voice::setSendSlewTime(Seconds slewTimeSeconds) noexcept {
    sendBus1Smoother_.setRampSeconds(slewTimeSeconds, sampleRate_);
    sendBus2Smoother_.setRampSeconds(slewTimeSeconds, sampleRate_);
    sendBus3Smoother_.setRampSeconds(slewTimeSeconds, sampleRate_);
}

void Voice::setPostOutputGain(double postOutputGain) noexcept {
    postOutputGain_ = std::clamp(postOutputGain, 0.0, kMaxPostOutputGain);
    postOutputGainSmoother_.setTarget(postOutputGain_);
}

void Voice::setPostGain(double postGain) noexcept {
    setPostOutputGain(postGain);
}

void Voice::setPostPanPosition(double panPosition) noexcept {
    postPanPosition_ = clampPostPanPosition(panPosition);
    postPanSmoother_.setTarget(postPanPosition_);
}

void Voice::setPostHpfCutoffHz(double cutoffHz) noexcept {
    postHpfCutoffHz_ = clampPostFilterCutoffHz(cutoffHz);
    updatePostHpfCoefficients();
    refreshPostStageBypassFlags();
}

void Voice::setPostHpfQ(double q) noexcept {
    postHpfQ_ = clampPostFilterQ(q);
    updatePostHpfCoefficients();
    refreshPostStageBypassFlags();
}

void Voice::setPostLpfCutoffHz(double cutoffHz) noexcept {
    postLpfCutoffHz_ = clampPostFilterCutoffHz(cutoffHz);
    updatePostLpfCoefficients();
    refreshPostStageBypassFlags();
}

void Voice::setPostLpfQ(double q) noexcept {
    postLpfQ_ = clampPostFilterQ(q);
    updatePostLpfCoefficients();
    refreshPostStageBypassFlags();
}

double Voice::postHpfCutoffHz() const noexcept {
    return postHpfCutoffHz_;
}

double Voice::postHpfQ() const noexcept {
    return postHpfQ_;
}

double Voice::postLpfCutoffHz() const noexcept {
    return postLpfCutoffHz_;
}

double Voice::postLpfQ() const noexcept {
    return postLpfQ_;
}

double Voice::postPanCurrent() const noexcept {
    return postPanSmoother_.current();
}

double Voice::postPanTarget() const noexcept {
    return postPanPosition_;
}

double Voice::postOutputGainCurrent() const noexcept {
    return postOutputGainSmoother_.current();
}

double Voice::postOutputGainTarget() const noexcept {
    return postOutputGain_;
}

void Voice::setSendReverb(double sendReverb) noexcept {
    setSendBus1(clampSendReverb(sendReverb));
}

void Voice::setSendBus1(double sendBus1) noexcept {
    sendBus1_ = clampSendBus1(sendBus1);
    sendBus1Smoother_.setTarget(sendBus1_);
}

void Voice::setSendBus2(double sendBus2) noexcept {
    sendBus2_ = clampSendBus2(sendBus2);
    sendBus2Smoother_.setTarget(sendBus2_);
}

void Voice::setSendBus3(double sendBus3) noexcept {
    sendBus3_ = clampSendBus3(sendBus3);
    sendBus3Smoother_.setTarget(sendBus3_);
}

void Voice::setRecordMode(RecordMode recordMode) noexcept {
    recordingStateMachine_.setRecordMode(recordMode);
}

Status Voice::setRecordOnceSpanFrames(std::uint64_t frames) noexcept {
    return recordingStateMachine_.setRecordOnceSpanFrames(frames);
}

void Voice::cutToPositionAndRate(Seconds targetPositionSeconds, double newHeadPlaybackRate) noexcept {
    if (!(sampleRate_ > 0.0)) {
        return;
    }

    const double phaseFrames = targetPositionSeconds * sampleRate_;
    transport_.cutToPositionAndRate(phaseFrames, clampPlaybackRate(newHeadPlaybackRate));
}

Status Voice::cutToNormalizedPosition(Seconds normalizedPosition) noexcept {
    if (!initialized_ || !(sampleRate_ > 0.0)) {
        return Status {StatusCode::InvalidState};
    }
    if (!std::isfinite(normalizedPosition) || normalizedPosition < 0.0 || normalizedPosition > 1.0) {
        return Status {StatusCode::InvalidArgument};
    }
    if (loopEndFrame_ <= loopStartFrame_) {
        return Status {StatusCode::InvalidState};
    }

    const double startFrame = static_cast<double>(loopStartFrame_);
    const double spanFrames = static_cast<double>(loopEndFrame_ - loopStartFrame_);
    const double targetFrame = startFrame + (normalizedPosition * spanFrames);
    transport_.cutToPositionAndRate(targetFrame, activeHeadPlaybackRate());
    return Status::okStatus();
}

Status Voice::setLoopBoundariesFrames(std::uint32_t loopStartFrame, std::uint32_t loopEndFrame) noexcept {
    if (!initialized_) {
        return Status {StatusCode::InvalidState};
    }
    if (loopEndFrame <= loopStartFrame || loopEndFrame > bufferFrames_) {
        return Status {StatusCode::InvalidArgument};
    }

    loopStartFrame_ = loopStartFrame;
    loopEndFrame_ = loopEndFrame;
    resetRecordSessionPostProcessTracking();
    transport_.setLoopRegion(loopStartFrame_, loopEndFrame_);
    for (const std::uint8_t midiNote : activeNoteIndices_) {
        NoteHead& noteHead = noteHeads_[midiNote];
        noteHead.phaseFrames = wrapToLoopRange(noteHead.phaseFrames);
        if (noteHead.boundaryCrossfadeActive) {
            noteHead.boundaryOutgoingPhaseFrames = wrapToLoopRange(noteHead.boundaryOutgoingPhaseFrames);
        }
    }
    if (hasLastNoteHeadPhase_) {
        lastNoteHeadPhaseFrames_ = wrapToLoopRange(lastNoteHeadPhaseFrames_);
    }

    const double phase = transport_.activeHeadPhase();
    const bool phaseOutsideLoop =
        phase < static_cast<double>(loopStartFrame_) || phase >= static_cast<double>(loopEndFrame_);
    const bool shouldForceCut = phaseOutsideLoop && !isActiveHeadFadingOut();
    if (isHeadDebugLoggingEnabled()) {
        std::fprintf(stderr,
                     "[HEADDBG_BOUNDARY_SET voice=%u t=%.3fs loop=[%u,%u) phase=%.2f outside=%d forceCut=%d "
                     "activeState=%s activeRate=%.4f]\n",
                     voiceId_.value,
                     sampleRate_ > 0.0 ? (static_cast<double>(absoluteSampleTime_) / sampleRate_) : 0.0,
                     loopStartFrame_,
                     loopEndFrame_,
                     phase,
                     phaseOutsideLoop ? 1 : 0,
                     shouldForceCut ? 1 : 0,
                     headStateName(transport_.activeHeadState()),
                     activeHeadPlaybackRate());
    }
    if (isHeadDebugLoggingEnabled() && phaseOutsideLoop) {
        std::fprintf(stderr,
                     "[HEADDBG_BOUNDARY voice=%u t=%.3fs outside=1 forceCut=%d phase=%.2f loop=[%u,%u) "
                     "activeState=%s activeRate=%.4f\n",
                     voiceId_.value,
                     sampleRate_ > 0.0 ? (static_cast<double>(absoluteSampleTime_) / sampleRate_) : 0.0,
                     shouldForceCut ? 1 : 0,
                     phase,
                     loopStartFrame_,
                     loopEndFrame_,
                     headStateName(transport_.activeHeadState()),
                     activeHeadPlaybackRate());
    }
    if (shouldForceCut) {
        const double currentRate = activeHeadPlaybackRate();
        const double loopStart = static_cast<double>(loopStartFrame_);
        const double loopEnd = static_cast<double>(loopEndFrame_);
        const double loopLength = loopEnd - loopStart;
        auto wrapToLoop = [&](double value) {
            double wrapped = std::fmod(value - loopStart, loopLength);
            if (wrapped < 0.0) {
                wrapped += loopLength;
            }
            return loopStart + wrapped;
        };
        const double targetFrame = wrapToLoop(phase);
        transport_.cutToPositionAndRate(targetFrame, currentRate);

        if (recordingStateMachine_.recordState() == RecordState::RecordingStopping) {
            resetStoppingWriteState(loopEndFrame_);
            stoppingWriteState_.cursorActive = true;
            stoppingWriteState_.isPrepend = currentRate < 0.0;
            beginStoppingWriteAtReadPhase(transport_.activeHeadPhase(), stoppingWriteState_.isPrepend);
        }
    }

    if (recordedStartFrame_ > loopEndFrame_) {
        recordedStartFrame_ = loopStartFrame_;
    }
    if (recordedEndFrame_ < loopStartFrame_) {
        recordedEndFrame_ = loopEndFrame_;
    }

    return Status::okStatus();
}

Status Voice::loadAudioData(const AudioSample* sourceLeft,
                            const AudioSample* sourceRight,
                            std::uint32_t sourceFrames) noexcept {
    if (!initialized_) {
        return Status {StatusCode::InvalidState};
    }
    if (sourceLeft == nullptr || sourceRight == nullptr) {
        return Status {StatusCode::NullPointer};
    }
    if (sourceFrames == 0 || sourceFrames > bufferFrames_) {
        return Status {StatusCode::InvalidArgument};
    }

    std::copy_n(sourceLeft, sourceFrames, bufferLeft_);
    std::copy_n(sourceRight, sourceFrames, bufferRight_);
    std::fill(bufferLeft_ + sourceFrames, bufferLeft_ + bufferFrames_, 0.0);
    std::fill(bufferRight_ + sourceFrames, bufferRight_ + bufferFrames_, 0.0);

    loopStartFrame_ = 0;
    loopEndFrame_ = sourceFrames;
    recordedStartFrame_ = 0;
    recordedEndFrame_ = sourceFrames;
    hasRecordedReferenceSpan_ = true;
    recordedReferenceStartFrame_ = 0;
    recordedReferenceEndFrame_ = sourceFrames;
    hasRecordedWrite_ = sourceFrames > 0;
    if (wrapCount_ == nullptr) {
        wrapCount_ = std::make_unique<std::atomic<std::uint64_t>>(0);
    }
    wrapCount_->store(0, std::memory_order_relaxed);
    resetStoppingWriteState(loopEndFrame_);
    resetRecordSessionPostProcessTracking();
    clearAllNoteHeads();
    hasLastNoteHeadPhase_ = false;
    lastNoteHeadPhaseFrames_ = static_cast<double>(loopStartFrame_);

    transport_.setLoopRegion(loopStartFrame_, loopEndFrame_);
    const double currentRate = activeHeadPlaybackRate();
    const double targetFrame = currentRate < 0.0 ? static_cast<double>(loopEndFrame_) : 0.0;
    transport_.cutToPositionAndRate(targetFrame, currentRate);

    return Status::okStatus();
}

Status Voice::clearAudioData() noexcept {
    if (!initialized_) {
        return Status {StatusCode::InvalidState};
    }

    std::fill(bufferLeft_, bufferLeft_ + bufferFrames_, 0.0);
    std::fill(bufferRight_, bufferRight_ + bufferFrames_, 0.0);

    recordedStartFrame_ = loopStartFrame_;
    recordedEndFrame_ = loopEndFrame_;
    hasRecordedReferenceSpan_ = false;
    recordedReferenceStartFrame_ = loopStartFrame_;
    recordedReferenceEndFrame_ = loopEndFrame_;
    hasRecordedWrite_ = false;
    if (wrapCount_ == nullptr) {
        wrapCount_ = std::make_unique<std::atomic<std::uint64_t>>(0);
    }
    wrapCount_->store(0, std::memory_order_relaxed);
    resetStoppingWriteState(loopEndFrame_);
    resetRecordSessionPostProcessTracking();
    clearAllNoteHeads();
    hasLastNoteHeadPhase_ = false;
    lastNoteHeadPhaseFrames_ = static_cast<double>(loopStartFrame_);

    return Status::okStatus();
}

Seconds Voice::activeHeadPositionSeconds() const noexcept {
    if (!(sampleRate_ > 0.0)) {
        return 0.0;
    }
    return transport_.activeHeadPhase() / sampleRate_;
}

Seconds Voice::inactiveHeadPositionSeconds() const noexcept {
    if (!(sampleRate_ > 0.0)) {
        return 0.0;
    }
    return transport_.inactiveHeadPhase() / sampleRate_;
}

Seconds Voice::displayHeadPositionSeconds() const noexcept {
    if (!(sampleRate_ > 0.0)) {
        return 0.0;
    }
    return transport_.displayHeadPhase() / sampleRate_;
}

double Voice::activeHeadPlaybackRate() const noexcept {
    return transport_.activeHeadRate();
}

double Voice::inactiveHeadPlaybackRate() const noexcept {
    return transport_.inactiveHeadRate();
}

std::vector<Voice::PlayheadSnapshot> Voice::getPlayheadSnapshots() const {
    std::vector<PlayheadSnapshot> snapshots {};
    snapshots.reserve(2 + activeNoteIndices_.size());

    auto makeTransportSnapshot = [&](PlayheadKind kind, bool active) {
        PlayheadSnapshot snapshot {};
        snapshot.kind = kind;
        snapshot.state = active ? transport_.activeHeadState() : transport_.inactiveHeadState();
        const double phase = active ? transport_.activeHeadPhase() : transport_.inactiveHeadPhase();
        snapshot.positionSeconds = sampleRate_ > 0.0 ? (phase / sampleRate_) : 0.0;
        snapshot.normalizedPosition = normalizeHeadPosition(phase);
        snapshot.playbackRate = active ? transport_.activeHeadRate() : transport_.inactiveHeadRate();
        snapshot.envelopeLevel = snapshot.state == HeadState::Stopped ? 0.0 : 1.0;
        snapshot.midiNote = 0;
        snapshot.releasing = snapshot.state == HeadState::FadeOut;
        return snapshot;
    };

    snapshots.push_back(makeTransportSnapshot(PlayheadKind::TransportActive, true));
    snapshots.push_back(makeTransportSnapshot(PlayheadKind::TransportInactive, false));

    for (const std::uint8_t midiNote : activeNoteIndices_) {
        const NoteHead& head = noteHeads_[midiNote];
        PlayheadSnapshot snapshot {};
        snapshot.kind = PlayheadKind::Note;
        snapshot.state = noteStageToHeadState(head.stage);
        snapshot.positionSeconds = sampleRate_ > 0.0 ? (head.phaseFrames / sampleRate_) : 0.0;
        snapshot.normalizedPosition = normalizeHeadPosition(head.phaseFrames);
        // Keep note-head snapshot rates aligned with the same multiplicative model
        // used by audio rendering: base sample-rate compensation * user rate * note multiplier.
        snapshot.playbackRate = composeNotePlaybackRate(transport_.activeHeadRate(), head.noteMultiplier);
        snapshot.envelopeLevel = head.envelopeLevel;
        snapshot.midiNote = head.midiNote;
        snapshot.releasing = head.stage == NoteEnvelopeStage::Release;
        snapshots.push_back(snapshot);
    }

    return snapshots;
}

bool Voice::isActiveHeadFadingOut() const noexcept {
    return transport_.activeHeadState() == HeadState::FadeOut;
}

std::uint32_t Voice::bufferFrames() const noexcept {
    return bufferFrames_;
}

std::uint32_t Voice::loopStartFrame() const noexcept {
    return loopStartFrame_;
}

std::uint32_t Voice::loopEndFrame() const noexcept {
    return loopEndFrame_;
}

std::uint32_t Voice::recordedStartFrame() const noexcept {
    return recordedStartFrame_;
}

std::uint32_t Voice::recordedEndFrame() const noexcept {
    return recordedEndFrame_;
}

bool Voice::hasRecordedReferenceSpan() const noexcept {
    return hasRecordedReferenceSpan_;
}

std::uint32_t Voice::recordedReferenceStartFrame() const noexcept {
    return recordedReferenceStartFrame_;
}

std::uint32_t Voice::recordedReferenceEndFrame() const noexcept {
    return recordedReferenceEndFrame_;
}

std::uint64_t Voice::wrapCount() const noexcept {
    if (wrapCount_ == nullptr) {
        return 0;
    }
    return wrapCount_->load(std::memory_order_relaxed);
}

void Voice::prepareStages(Seconds sampleRate) noexcept {
    preFilter_.prepare(sampleRate);
    preFilter_.reset();
    postFilter_.prepare(sampleRate);
    postFilter_.reset();
    setPostHpfCutoffHz(postHpfCutoffHz_);
    setPostHpfQ(postHpfQ_);
    setPostLpfCutoffHz(postLpfCutoffHz_);
    setPostLpfQ(postLpfQ_);
    resetPostBiquads();
    tape_.prepare(sampleRate);
    tape_.reset();
}

StereoSvfStage& Voice::preFilterStage() noexcept {
    return preFilter_;
}

StereoSvfStage& Voice::postFilterStage() noexcept {
    return postFilter_;
}

const StereoSvfStage& Voice::preFilterStage() const noexcept {
    return preFilter_;
}

const StereoSvfStage& Voice::postFilterStage() const noexcept {
    return postFilter_;
}

StereoTapeStage& Voice::tapeStage() noexcept {
    return tape_;
}

const StereoTapeStage& Voice::tapeStage() const noexcept {
    return tape_;
}

Status Voice::processBlock(const ProcessContext& context) noexcept {
    if (!initialized_) {
        return Status {StatusCode::InvalidState};
    }
    if (context.numFrames == 0) {
        return Status::okStatus();
    }
    if (context.outputLeft == nullptr || context.outputRight == nullptr
        || context.inputLeft == nullptr || context.inputRight == nullptr) {
        return Status {StatusCode::NullPointer};
    }

    AudioSample transportInputLeft = 0.0;
    AudioSample transportInputRight = 0.0;
    AudioSample transportOutputLeft = 0.0;
    AudioSample transportOutputRight = 0.0;

    for (std::uint32_t frame = 0; frame < context.numFrames; ++frame) {
        if (frame == 0 && pendingRecordModeTransitionEvent_) {
            emitEvent(EventType::RecordModeTransition, 0);
            pendingRecordModeTransitionEvent_ = false;
        }

        const double phaseBeforeFrame = transport_.activeHeadPhase();
        // Canonical per-frame loop rate for this voice. Notes are always derived
        // from this value so user rate and source-rate base stay multiplicative.
        const double playbackRate =
            clampPlaybackRate(playbackRateSmoother_.nextSample() * advanceTapeStopFactor());
        const double smoothedBufferKeepGain = bufferKeepGainSmoother_.nextSample();
        const double smoothedInputWriteGain = inputWriteGainSmoother_.nextSample();
        recordingStateMachine_.setTargetBufferKeepGain(smoothedBufferKeepGain);
        recordingStateMachine_.setTargetInputWriteGain(smoothedInputWriteGain);

        transport_.setPlaybackRate(playbackRate);
        processTransportPeriodicReset(playbackRate);

        const RecordState previousRecordState = recordingStateMachine_.recordState();
        const RecordingFrameDecision recordDecision = recordingStateMachine_.processFrame(playbackRate);
        const RecordState currentRecordState = recordingStateMachine_.recordState();
        const bool transitionedToStopped =
            previousRecordState != RecordState::RecordingStopped && currentRecordState == RecordState::RecordingStopped;
        // RecordOnce auto-stop disarms the state-machine's record-enabled flag from
        // the audio thread. Mirror that into the voice-visible flag so host/UI
        // polling reflects the stopped state.
        recordEnabled_ = recordingStateMachine_.recordEnabled();

        if (previousRecordState == RecordState::RecordingStopped
            && currentRecordState == RecordState::RecordingActive) {
            resetRecordSessionPostProcessTracking();
            recordSessionTelemetry_.directionIsPrepend = playbackRate < 0.0;
            recordSessionTelemetry_.postRollHoldFrames = calculatePostRollHoldFrames();
        }

        const bool shouldWrite = recordDecision.recordState != RecordState::RecordingStopped;
        const bool stoppingWrite = recordDecision.recordState == RecordState::RecordingStopping;
        transport_.setRecordEnabled(shouldWrite && !stoppingWrite);

        double preFilteredLeft = context.inputLeft[frame];
        double preFilteredRight = context.inputRight[frame];
        preFilter_.processSample(context.inputLeft[frame], context.inputRight[frame], preFilteredLeft, preFilteredRight);

        const double recordInputLeft = context.recordMixLeft != nullptr ? context.recordMixLeft[frame] : preFilteredLeft;
        const double recordInputRight = context.recordMixRight != nullptr ? context.recordMixRight[frame] : preFilteredRight;

        const double effectiveInputWriteGain = recordDecision.effectiveInputWriteGain;
        const double effectiveBufferKeepGain = recordDecision.effectiveBufferKeepGain;
        transportInputLeft = recordInputLeft;
        transportInputRight = recordInputRight;

        emitRecordStateTransitions(previousRecordState,
                                   currentRecordState,
                                   frame,
                                   recordDecision.boundaryCapturedThisFrame);

        if (recordDecision.boundaryCapturedThisFrame) {
            beginBoundaryStoppingWrite(recordDecision, phaseBeforeFrame);
        }
        applyStoppingCompensationIfNeeded(stoppingWrite);
        const bool stoppingGapPendingBeforeConsume = stoppingWriteState_.pendingGapReadIndex < stoppingWriteState_.pendingGapCount;
        consumePendingStoppingWriteGap(recordInputLeft,
                                       recordInputRight,
                                       effectiveBufferKeepGain,
                                       effectiveInputWriteGain);

        CoreTransport::ProcessContext transportContext {};
        transportContext.inputLeft = &transportInputLeft;
        transportContext.inputRight = &transportInputRight;
        transportContext.outputLeft = &transportOutputLeft;
        transportContext.outputRight = &transportOutputRight;
        transportContext.numFrames = 1;
        transportContext.bufferKeepGain = effectiveBufferKeepGain;
        transportContext.inputWriteGain = effectiveInputWriteGain;
        transport_.processBlock(transportContext);

        writeStoppingContinuationFrame(recordInputLeft,
                                       recordInputRight,
                                       effectiveBufferKeepGain,
                                       effectiveInputWriteGain,
                                       stoppingWrite,
                                       stoppingGapPendingBeforeConsume);

        double sampleLeft = transportOutputLeft;
        double sampleRight = transportOutputRight;
        double noteSumLeft = 0.0;
        double noteSumRight = 0.0;
        processNoteHeadsFrame(playbackRate, &noteSumLeft, &noteSumRight);
        sampleLeft += noteSumLeft;
        sampleRight += noteSumRight;

        tape_.processSample(sampleLeft, sampleRight);
        postFilter_.processSample(sampleLeft, sampleRight, sampleLeft, sampleRight);
        if (!postHpfBypass_) {
            sampleLeft = processBiquadOne(postHpfStage1_.left, postHpfStage1_, sampleLeft);
            sampleRight = processBiquadOne(postHpfStage1_.right, postHpfStage1_, sampleRight);
            sampleLeft = processBiquadOne(postHpfStage2_.left, postHpfStage2_, sampleLeft);
            sampleRight = processBiquadOne(postHpfStage2_.right, postHpfStage2_, sampleRight);
        }
        if (!postLpfBypass_) {
            sampleLeft = processBiquadOne(postLpfStage1_.left, postLpfStage1_, sampleLeft);
            sampleRight = processBiquadOne(postLpfStage1_.right, postLpfStage1_, sampleRight);
            sampleLeft = processBiquadOne(postLpfStage2_.left, postLpfStage2_, sampleLeft);
            sampleRight = processBiquadOne(postLpfStage2_.right, postLpfStage2_, sampleRight);
        }

        const double postOutputGain = postOutputGainSmoother_.nextSample();
        const double postPan = postPanSmoother_.nextSample();
        const double panRadians = (postPan + 1.0) * (kPi * 0.25);
        const double postPanLeftGain = std::cos(panRadians);
        const double postPanRightGain = std::sin(panRadians);
        sampleLeft *= postOutputGain * postPanLeftGain;
        sampleRight *= postOutputGain * postPanRightGain;

        context.outputLeft[frame] = sampleLeft;
        context.outputRight[frame] = sampleRight;

        const double sendBus1 = sendBus1Smoother_.nextSample();
        const double sendBus2 = sendBus2Smoother_.nextSample();
        const double sendBus3 = sendBus3Smoother_.nextSample();
        if (context.sendReverbLeft != nullptr && context.sendReverbRight != nullptr) {
            context.sendReverbLeft[frame] = sampleLeft * sendBus1;
            context.sendReverbRight[frame] = sampleRight * sendBus1;
        }
        if (context.sendBus1Left != nullptr && context.sendBus1Right != nullptr) {
            context.sendBus1Left[frame] = sampleLeft * sendBus1;
            context.sendBus1Right[frame] = sampleRight * sendBus1;
        }
        if (context.sendBus2Left != nullptr && context.sendBus2Right != nullptr) {
            context.sendBus2Left[frame] = sampleLeft * sendBus2;
            context.sendBus2Right[frame] = sampleRight * sendBus2;
        }
        if (context.sendBus3Left != nullptr && context.sendBus3Right != nullptr) {
            context.sendBus3Left[frame] = sampleLeft * sendBus3;
            context.sendBus3Right[frame] = sampleRight * sendBus3;
        }

        const double currentPhase = transport_.activeHeadPhase();
        if (detectWrap(phaseBeforeFrame, currentPhase, playbackRate)) {
            if (previousRecordState == RecordState::RecordingActive) {
                recordSessionTelemetry_.crossedBoundaryWhileRecording = true;
                recordingStateMachine_.notifyLoopWrappedWhileRecording();
            }
            if (wrapCount_ != nullptr) {
                wrapCount_->fetch_add(1, std::memory_order_relaxed);
            }
            emitEvent(EventType::LoopWrapped, frame);
        }
        if (recordDecision.recordState == RecordState::RecordingActive) {
            captureActiveWriteTelemetryAndShadowWrite();
        }
        if (transitionedToStopped) {
            stoppingWriteState_.compensateSpanActive = false;
            stoppingWriteState_.compensateFrames = 0;
            resetRecordSessionPostProcessTracking();
        }
    }

    if (isHeadDebugLoggingEnabled() && sampleRate_ > 0.0) {
        const std::uint64_t blockEndSampleTime = absoluteSampleTime_ + context.numFrames;
        if (nextDebugHeadLogSampleTime_ == 0 || blockEndSampleTime >= nextDebugHeadLogSampleTime_) {
            const auto transportSnapshot = transport_.transportStateSnapshot();
            const auto activeState = transport_.activeHeadState();
            const auto inactiveState = transport_.inactiveHeadState();
            std::fprintf(stderr,
                         "[HEADDBG voice=%u t=%.3fs req=%d aud=%d fullStop=%d recEn=%d recState=%d loop=[%u,%u) "
                         "active{phase=%.2f rate=%.4f state=%s} "
                         "inactive{phase=%.2f rate=%.4f state=%s}\n",
                         voiceId_.value,
                         static_cast<double>(blockEndSampleTime) / sampleRate_,
                         transportSnapshot.playbackRequested ? 1 : 0,
                         transportSnapshot.playbackAudible ? 1 : 0,
                         transportSnapshot.fullyStopped ? 1 : 0,
                         recordEnabled_ ? 1 : 0,
                         static_cast<int>(recordingStateMachine_.recordState()),
                         loopStartFrame_,
                         loopEndFrame_,
                         transport_.activeHeadPhase(),
                         transport_.activeHeadRate(),
                         headStateName(activeState),
                         transport_.inactiveHeadPhase(),
                         transport_.inactiveHeadRate(),
                         headStateName(inactiveState));

            const auto intervalSamples = static_cast<std::uint64_t>(
                std::llround(sampleRate_ * kHeadDebugIntervalSeconds));
            nextDebugHeadLogSampleTime_ =
                blockEndSampleTime + std::max<std::uint64_t>(1u, intervalSamples);
        }
    }

    absoluteSampleTime_ += context.numFrames;
    return Status::okStatus();
}

double Voice::wrapToLoopRange(double phaseFrames) const noexcept {
    const double loopStart = static_cast<double>(loopStartFrame_);
    const double loopEnd = static_cast<double>(loopEndFrame_);
    const double loopLength = loopEnd - loopStart;
    if (!(loopLength > 0.0)) {
        return loopStart;
    }

    double wrapped = std::fmod(phaseFrames - loopStart, loopLength);
    if (wrapped < 0.0) {
        wrapped += loopLength;
    }
    return loopStart + wrapped;
}

double Voice::normalizeHeadPosition(double phaseFrames) const noexcept {
    const double loopStart = static_cast<double>(loopStartFrame_);
    const double loopEnd = static_cast<double>(loopEndFrame_);
    const double loopLength = loopEnd - loopStart;
    if (!(loopLength > 0.0)) {
        return 0.0;
    }

    double normalized = (phaseFrames - loopStart) / loopLength;
    normalized -= std::floor(normalized);
    if (normalized < 0.0) {
        normalized += 1.0;
    }
    return normalized;
}

double Voice::startPhaseForMode(double currentLoopRate) const noexcept {
    if (notePlaybackParams_.startMode == NoteHeadStartMode::LastNoteHead) {
        if (hasLastNoteHeadPhase_) {
            return wrapToLoopRange(lastNoteHeadPhaseFrames_);
        }
        return wrapToLoopRange(transport_.activeHeadPhase());
    }

    return currentLoopRate < 0.0
        ? static_cast<double>(loopEndFrame_)
        : static_cast<double>(loopStartFrame_);
}

double Voice::randomPercentUpTo(double maxPercent) noexcept {
    if (!(maxPercent > 0.0)) {
        return 0.0;
    }

    noteStartRandomState_ = (noteStartRandomState_ * 1664525u) + 1013904223u;
    const double unit = static_cast<double>(noteStartRandomState_) / 4294967295.0;
    return unit * maxPercent;
}

std::uint32_t Voice::wrapFrameIndex(double framePosition, std::uint32_t bufferFrames) noexcept {
    if (bufferFrames == 0) {
        return 0;
    }

    const double frames = static_cast<double>(bufferFrames);
    double wrapped = std::fmod(framePosition, frames);
    if (wrapped < 0.0) {
        wrapped += frames;
    }
    return static_cast<std::uint32_t>(wrapped) % bufferFrames;
}

double Voice::readHermiteAtPhase(const AudioSample* channelBuffer,
                                 std::uint32_t bufferFrames,
                                 double phaseFrames) noexcept {
    if (channelBuffer == nullptr || bufferFrames == 0) {
        return 0.0;
    }

    const double base = std::floor(phaseFrames);
    const double fraction = phaseFrames - base;
    const auto i0 = wrapFrameIndex(base, bufferFrames);
    const auto im1 = wrapFrameIndex(base - 1.0, bufferFrames);
    const auto i1 = wrapFrameIndex(base + 1.0, bufferFrames);
    const auto i2 = wrapFrameIndex(base + 2.0, bufferFrames);
    return SubHead::hermite4Point3rdOrder(channelBuffer[im1],
                                          channelBuffer[i0],
                                          channelBuffer[i1],
                                          channelBuffer[i2],
                                          fraction);
}

void Voice::beginAttack(NoteHead& head) noexcept {
    head.active = true;
    head.stage = NoteEnvelopeStage::Attack;
    head.stageStartLevel = head.envelopeLevel;
    head.stageElapsedSeconds = 0.0;
}

void Voice::beginDecay(NoteHead& head) noexcept {
    head.stage = NoteEnvelopeStage::Decay;
    head.stageStartLevel = head.envelopeLevel;
    head.stageElapsedSeconds = 0.0;
}

void Voice::beginSustain(NoteHead& head) noexcept {
    head.stage = NoteEnvelopeStage::Sustain;
    head.stageStartLevel = notePlaybackParams_.adsr.sustainLevel;
    head.stageElapsedSeconds = 0.0;
    head.envelopeLevel = notePlaybackParams_.adsr.sustainLevel;
}

void Voice::beginRelease(NoteHead& head) noexcept {
    if (!head.active) {
        return;
    }
    head.stage = NoteEnvelopeStage::Release;
    head.stageStartLevel = head.envelopeLevel;
    head.stageElapsedSeconds = 0.0;
}

void Voice::activateNoteHead(std::uint8_t midiNote) noexcept {
    if (midiNote >= noteHeads_.size()) {
        return;
    }
    if (noteHeadActiveIndexByMidi_[midiNote] >= 0) {
        return;
    }

    NoteHead& head = noteHeads_[midiNote];
    head.active = true;
    head.midiNote = midiNote;
    noteHeadActiveIndexByMidi_[midiNote] = static_cast<std::int16_t>(activeNoteIndices_.size());
    activeNoteIndices_.push_back(midiNote);
}

void Voice::deactivate(NoteHead& head) noexcept {
    const std::uint8_t midiNote = head.midiNote;
    if (midiNote < noteHeads_.size()) {
        const std::int16_t activeIndex = noteHeadActiveIndexByMidi_[midiNote];
        if (activeIndex >= 0 && static_cast<std::size_t>(activeIndex) < activeNoteIndices_.size()
            && activeNoteIndices_[static_cast<std::size_t>(activeIndex)] == midiNote) {
            const std::uint8_t movedMidi = activeNoteIndices_.back();
            activeNoteIndices_[static_cast<std::size_t>(activeIndex)] = movedMidi;
            noteHeadActiveIndexByMidi_[movedMidi] = activeIndex;
            activeNoteIndices_.pop_back();
            noteHeadActiveIndexByMidi_[midiNote] = -1;
        }
    }

    head.active = false;
    head.stage = NoteEnvelopeStage::Inactive;
    head.envelopeLevel = 0.0;
    head.stageStartLevel = 0.0;
    head.stageElapsedSeconds = 0.0;
    head.boundaryCrossfadeActive = false;
    head.boundaryOutgoingPhaseFrames = 0.0;
    head.boundaryFadeValue = 1.0;
    head.boundaryFadeIncrement = 1.0;
}

void Voice::clearAllNoteHeads() noexcept {
    while (!activeNoteIndices_.empty()) {
        deactivate(noteHeads_[activeNoteIndices_.back()]);
    }
    noteHeadActiveIndexByMidi_.fill(-1);
}

double Voice::stepEnvelope(NoteHead& head, Seconds dtSeconds) noexcept {
    const auto& adsr = notePlaybackParams_.adsr;
    switch (head.stage) {
        case NoteEnvelopeStage::Inactive:
            deactivate(head);
            return 0.0;
        case NoteEnvelopeStage::Attack: {
            if (!(adsr.attackSeconds > 0.0)) {
                head.envelopeLevel = 1.0;
                beginDecay(head);
                return head.envelopeLevel;
            }
            head.stageElapsedSeconds += dtSeconds;
            const double t = std::clamp(head.stageElapsedSeconds / adsr.attackSeconds, 0.0, 1.0);
            head.envelopeLevel = head.stageStartLevel + ((1.0 - head.stageStartLevel) * t);
            if (t >= 1.0) {
                beginDecay(head);
            }
            return head.envelopeLevel;
        }
        case NoteEnvelopeStage::Decay: {
            if (!(adsr.decaySeconds > 0.0)) {
                beginSustain(head);
                return head.envelopeLevel;
            }
            head.stageElapsedSeconds += dtSeconds;
            const double t = std::clamp(head.stageElapsedSeconds / adsr.decaySeconds, 0.0, 1.0);
            const double sustain = adsr.sustainLevel;
            head.envelopeLevel = head.stageStartLevel + ((sustain - head.stageStartLevel) * t);
            if (t >= 1.0) {
                beginSustain(head);
            }
            return head.envelopeLevel;
        }
        case NoteEnvelopeStage::Sustain:
            head.envelopeLevel = adsr.sustainLevel;
            return head.envelopeLevel;
        case NoteEnvelopeStage::Release: {
            if (!(adsr.releaseSeconds > 0.0)) {
                deactivate(head);
                return 0.0;
            }
            head.stageElapsedSeconds += dtSeconds;
            const double t = std::clamp(head.stageElapsedSeconds / adsr.releaseSeconds, 0.0, 1.0);
            head.envelopeLevel = head.stageStartLevel + ((0.0 - head.stageStartLevel) * t);
            if (t >= 1.0) {
                deactivate(head);
                return 0.0;
            }
            return head.envelopeLevel;
        }
    }
    deactivate(head);
    return 0.0;
}

double Voice::noteBoundaryFadeIncrementForRate(double effectiveRate) const noexcept {
    const double safeSampleRate = sampleRate_ > 1.0 ? sampleRate_ : 48000.0;
    const double durationSamples = std::max(1.0, noteWrapCrossfadeTimeSeconds_ * safeSampleRate);
    const double rateScale = std::max(0.000001, std::abs(effectiveRate));
    return rateScale / durationSamples;
}

void Voice::advanceNotePhase(NoteHead& head, double effectiveRate) noexcept {
    if (!head.active) {
        return;
    }

    if (head.boundaryCrossfadeActive) {
        head.boundaryOutgoingPhaseFrames += effectiveRate;
        head.boundaryFadeValue = std::clamp(head.boundaryFadeValue - head.boundaryFadeIncrement, 0.0, 1.0);
        if (head.boundaryFadeValue <= 0.0) {
            head.boundaryCrossfadeActive = false;
            head.boundaryOutgoingPhaseFrames = 0.0;
            head.boundaryFadeValue = 1.0;
            head.boundaryFadeIncrement = 1.0;
        }
    }

    const double loopStart = static_cast<double>(loopStartFrame_);
    const double loopEnd = static_cast<double>(loopEndFrame_);
    const double nextPhase = head.phaseFrames + effectiveRate;
    const bool wrappedForward = effectiveRate >= 0.0 && nextPhase >= loopEnd;
    const bool wrappedBackward = effectiveRate < 0.0 && nextPhase < loopStart;
    if (wrappedForward || wrappedBackward) {
        head.boundaryCrossfadeActive = true;
        head.boundaryOutgoingPhaseFrames = nextPhase;
        head.boundaryFadeValue = 1.0;
        head.boundaryFadeIncrement = noteBoundaryFadeIncrementForRate(effectiveRate);
        head.phaseFrames = wrappedForward ? loopStart : loopEnd;
        return;
    }

    head.phaseFrames = nextPhase;
}

void Voice::processNoteHeadsFrame(double currentLoopRate, double* sumLeft, double* sumRight) noexcept {
    if (sumLeft == nullptr || sumRight == nullptr || bufferLeft_ == nullptr || bufferRight_ == nullptr || bufferFrames_ == 0) {
        return;
    }

    const double dtSeconds = sampleRate_ > 0.0 ? (1.0 / sampleRate_) : 0.0;
    std::size_t activeIndex = 0;
    while (activeIndex < activeNoteIndices_.size()) {
        NoteHead& head = noteHeads_[activeNoteIndices_[activeIndex]];

        const double envelope = stepEnvelope(head, dtSeconds);
        if (!head.active) {
            continue;
        }

        const double effectiveRate = composeNotePlaybackRate(currentLoopRate, head.noteMultiplier);
        if (envelope > 0.0) {
            const double incomingSampleLeft = readHermiteAtPhase(bufferLeft_, bufferFrames_, head.phaseFrames);
            const double incomingSampleRight = readHermiteAtPhase(bufferRight_, bufferFrames_, head.phaseFrames);
            if (head.boundaryCrossfadeActive) {
                const double outgoingSampleLeft =
                    readHermiteAtPhase(bufferLeft_, bufferFrames_, head.boundaryOutgoingPhaseFrames);
                const double outgoingSampleRight =
                    readHermiteAtPhase(bufferRight_, bufferFrames_, head.boundaryOutgoingPhaseFrames);
                const double outgoingGain = equalPowerFadeGain(head.boundaryFadeValue);
                const double incomingGain = equalPowerFadeGain(1.0 - head.boundaryFadeValue);
                *sumLeft += ((outgoingSampleLeft * outgoingGain) + (incomingSampleLeft * incomingGain)) * envelope;
                *sumRight += ((outgoingSampleRight * outgoingGain) + (incomingSampleRight * incomingGain)) * envelope;
            } else {
                *sumLeft += incomingSampleLeft * envelope;
                *sumRight += incomingSampleRight * envelope;
            }
        }

        advanceNotePhase(head, effectiveRate);
        hasLastNoteHeadPhase_ = true;
        lastNoteHeadPhaseFrames_ = head.phaseFrames;
        ++activeIndex;
    }
}

double Voice::effectiveLoopPlaybackRate() const noexcept {
    return clampPlaybackRate(userPlaybackRate_ * basePlaybackRate_);
}

bool Voice::tapeStopModeIncludesStart() const noexcept {
    return tapeStopMode_ == TapeStopMode::Start || tapeStopMode_ == TapeStopMode::StartStop;
}

bool Voice::tapeStopModeIncludesStop() const noexcept {
    return tapeStopMode_ == TapeStopMode::Stop || tapeStopMode_ == TapeStopMode::StartStop;
}

void Voice::resetTapeStopRamp(double factor) noexcept {
    tapeStopFactor_ = std::clamp(factor, kTapeStopMinFactor, kTapeStopMaxFactor);
    tapeStopRampProgress_ = 1.0;
    tapeStopRampProgressStep_ = 1.0;
    tapeStopRampStartLog_ = std::log(tapeStopFactor_);
    tapeStopRampDeltaLog_ = 0.0;
    tapeStopRampTargetFactor_ = tapeStopFactor_;
    tapeStopRampActive_ = false;
}

void Voice::startTapeStopRamp(double startFactor, double targetFactor) noexcept {
    const double clampedStart = std::clamp(startFactor, kTapeStopMinFactor, kTapeStopMaxFactor);
    const double clampedTarget = std::clamp(targetFactor, kTapeStopMinFactor, kTapeStopMaxFactor);
    tapeStopFactor_ = clampedStart;
    tapeStopRampTargetFactor_ = clampedTarget;

    if (!(noteWrapCrossfadeTimeSeconds_ > 0.0) || !(sampleRate_ > 0.0)
        || std::abs(clampedTarget - clampedStart) <= 1.0e-12) {
        resetTapeStopRamp(clampedTarget);
        return;
    }

    tapeStopRampStartLog_ = std::log(clampedStart);
    tapeStopRampDeltaLog_ = std::log(clampedTarget) - tapeStopRampStartLog_;
    tapeStopRampProgress_ = 0.0;
    const double progressStep = 1.0 / (noteWrapCrossfadeTimeSeconds_ * sampleRate_);
    tapeStopRampProgressStep_ = std::max(0.0, progressStep);
    tapeStopRampActive_ = true;
}

double Voice::advanceTapeStopFactor() noexcept {
    if (!tapeStopRampActive_) {
        return tapeStopFactor_;
    }

    const double t = std::clamp(tapeStopRampProgress_, 0.0, 1.0);
    const double easedT = easeInOutExpo01(t);
    tapeStopFactor_ = std::exp(tapeStopRampStartLog_ + (tapeStopRampDeltaLog_ * easedT));

    if (t >= 1.0 || tapeStopRampProgressStep_ <= 0.0) {
        resetTapeStopRamp(tapeStopRampTargetFactor_);
        return tapeStopFactor_;
    }

    tapeStopRampProgress_ = std::min(1.0, tapeStopRampProgress_ + tapeStopRampProgressStep_);
    if (tapeStopRampProgress_ >= 1.0) {
        resetTapeStopRamp(tapeStopRampTargetFactor_);
    }

    return tapeStopFactor_;
}

double Voice::composeNotePlaybackRate(double loopPlaybackRate, double noteMultiplier) noexcept {
    return clampPlaybackRate(loopPlaybackRate * noteMultiplier);
}

HeadState Voice::noteStageToHeadState(NoteEnvelopeStage stage) noexcept {
    switch (stage) {
        case NoteEnvelopeStage::Attack:
            return HeadState::FadeIn;
        case NoteEnvelopeStage::Decay:
        case NoteEnvelopeStage::Sustain:
            return HeadState::Playing;
        case NoteEnvelopeStage::Release:
            return HeadState::FadeOut;
        case NoteEnvelopeStage::Inactive:
            return HeadState::Stopped;
    }
    return HeadState::Stopped;
}

std::uint64_t Voice::noteResetIntervalSamples() const noexcept {
    if (!(sampleRate_ > 0.0) || !(notePlaybackParams_.resetEverySeconds > 0.0)) {
        return 0;
    }
    const auto intervalSamples =
        static_cast<std::uint64_t>(std::llround(notePlaybackParams_.resetEverySeconds * sampleRate_));
    return std::max<std::uint64_t>(1, intervalSamples);
}

void Voice::resetNoteResetCounterOnPlaybackStart() noexcept {
    noteResetElapsedSamples_ = 0;
    recomputeNoteResetNextTriggerFromElapsed();
}

void Voice::recomputeNoteResetNextTriggerFromElapsed() noexcept {
    const std::uint64_t intervalSamples = noteResetIntervalSamples();
    if (intervalSamples == 0) {
        noteResetNextTriggerSamples_ = 0;
        return;
    }
    noteResetNextTriggerSamples_ = ((noteResetElapsedSamples_ / intervalSamples) + 1) * intervalSamples;
}

void Voice::processTransportPeriodicReset(double currentLoopRate) noexcept {
    if (!playbackEnabled_) {
        return;
    }

    ++noteResetElapsedSamples_;
    const std::uint64_t intervalSamples = noteResetIntervalSamples();
    if (intervalSamples == 0 || noteResetNextTriggerSamples_ == 0
        || noteResetElapsedSamples_ < noteResetNextTriggerSamples_) {
        return;
    }

    const std::uint32_t loopFrameSpan = loopEndFrame_ - loopStartFrame_;
    if (loopFrameSpan > 0) {
        const double normalized = notePlaybackParams_.resetToPercent / 100.0;
        const double targetFrame = static_cast<double>(loopStartFrame_)
            + (normalized * static_cast<double>(loopFrameSpan));
        transport_.cutToPositionAndRate(targetFrame, currentLoopRate);
    }

    do {
        noteResetNextTriggerSamples_ += intervalSamples;
    } while (noteResetNextTriggerSamples_ <= noteResetElapsedSamples_);
}

void Voice::updateTransportMode() noexcept {
    const bool shouldWrite = recordEnabled_ || recordingStateMachine_.recordState() == RecordState::RecordingStopping;
    transport_.setRecordEnabled(shouldWrite);
}

void Voice::emitEvent(EventType eventType, std::uint32_t sampleOffsetInBlock) noexcept {
    if (scheduler_ == nullptr || !voiceId_.isValid()) {
        return;
    }

    EventRecord event {};
    event.eventType = eventType;
    event.voiceId = voiceId_;
    event.sampleOffsetInBlock = sampleOffsetInBlock;
    event.absoluteSampleTime = absoluteSampleTime_ + static_cast<std::uint64_t>(sampleOffsetInBlock);
    (void)scheduler_->emitEvent(event);
}

void Voice::emitRecordStateTransitions(RecordState previousState,
                                       RecordState currentState,
                                       std::uint32_t sampleOffsetInBlock,
                                       bool boundaryCapturedThisFrame) noexcept {
    if (boundaryCapturedThisFrame && currentState == RecordState::RecordingStopping) {
        emitEvent(EventType::RecordingStoppingEntered, sampleOffsetInBlock);
    }
    if (previousState != RecordState::RecordingStopped && currentState == RecordState::RecordingStopped) {
        emitEvent(EventType::RecordingStoppedEntered, sampleOffsetInBlock);
    }
}

bool Voice::detectWrap(double previousPhase, double currentPhase, double effectivePlaybackRate) const noexcept {
    if (effectivePlaybackRate > 0.0) {
        return currentPhase + 0.5 < previousPhase;
    }
    if (effectivePlaybackRate < 0.0) {
        return currentPhase > previousPhase + 0.5;
    }
    return false;
}

double Voice::clampPostFilterCutoffHz(double cutoffHz) const noexcept {
    const double clampedByRange = clampToRange(cutoffHz, ParameterRange {kMinPostFilterCutoffHz, kFilterCutoffHzRange.maximum});
    const double nyquistSafe = sampleRate_ > 0.0 ? (0.45 * sampleRate_) : kFilterCutoffHzRange.maximum;
    return std::min(clampedByRange, nyquistSafe);
}

double Voice::clampPostFilterQ(double q) noexcept {
    if (!std::isfinite(q)) {
        return kSqrtHalf;
    }
    return clampToRange(q, ParameterRange {kMinPostFilterQ, kMaxPostFilterQ});
}

double Voice::processBiquadOne(BiquadChannelState& state,
                               const StereoBiquad& biquad,
                               double input) noexcept {
    const double output = (biquad.b0 * input) + (biquad.b1 * state.x1) + (biquad.b2 * state.x2)
        - (biquad.a1 * state.y1) - (biquad.a2 * state.y2);
    state.x2 = state.x1;
    state.x1 = input;
    state.y2 = state.y1;
    state.y1 = output;
    return output;
}

void Voice::resetPostBiquads() noexcept {
    postHpfStage1_.left = BiquadChannelState {};
    postHpfStage1_.right = BiquadChannelState {};
    postHpfStage2_.left = BiquadChannelState {};
    postHpfStage2_.right = BiquadChannelState {};
    postLpfStage1_.left = BiquadChannelState {};
    postLpfStage1_.right = BiquadChannelState {};
    postLpfStage2_.left = BiquadChannelState {};
    postLpfStage2_.right = BiquadChannelState {};
}

void Voice::resetStoppingWriteState(std::uint32_t cursorFrame) noexcept {
    stoppingWriteState_ = StoppingWriteState {};
    stoppingWriteState_.cursorFrame = cursorFrame;
}

void Voice::beginBoundaryStoppingWrite(const RecordingFrameDecision& recordDecision,
                                       double phaseBeforeFrame) noexcept {
    resetStoppingWriteState(loopEndFrame_);
    stoppingWriteState_.cursorActive = true;
    stoppingWriteState_.isPrepend = recordDecision.postRollIsPrepend;

    hasRecordedReferenceSpan_ = true;
    recordedReferenceStartFrame_ = loopStartFrame_;
    recordedReferenceEndFrame_ = loopEndFrame_;

    recordSessionTelemetry_.directionIsPrepend = recordDecision.postRollIsPrepend;
    recordSessionTelemetry_.postRollHoldFrames = calculatePostRollHoldFrames();

    if (!beginStoppingWriteFromLastActiveWriteIndex(stoppingWriteState_.isPrepend)) {
        beginStoppingWriteAtReadPhase(phaseBeforeFrame, stoppingWriteState_.isPrepend);
    }
    queueStoppingWriteGap(stoppingWriteState_.isPrepend);
    if (stoppingWriteState_.isPrepend) {
        stoppingWriteState_.compensateSpanActive = stoppingWriteState_.cursorFrame == loopStartFrame_;
    } else {
        stoppingWriteState_.compensateSpanActive =
            loopEndFrame_ > 0 && (stoppingWriteState_.cursorFrame + 1u) == loopEndFrame_;
    }
}

void Voice::applyStoppingCompensationIfNeeded(bool stoppingWrite) noexcept {
    if (!stoppingWrite || !stoppingWriteState_.compensateSpanActive) {
        return;
    }

    ++stoppingWriteState_.compensateFrames;
    if (stoppingWriteState_.isPrepend) {
        const std::uint32_t available = std::min(stoppingWriteState_.compensateFrames, loopStartFrame_);
        recordedStartFrame_ = std::min(recordedStartFrame_, loopStartFrame_ - available);
        return;
    }

    if (loopEndFrame_ < bufferFrames_) {
        const std::uint64_t logicalEnd = static_cast<std::uint64_t>(loopEndFrame_)
            + static_cast<std::uint64_t>(stoppingWriteState_.compensateFrames);
        const std::uint32_t clampedEnd = static_cast<std::uint32_t>(
            std::min<std::uint64_t>(logicalEnd, bufferFrames_));
        recordedEndFrame_ = std::max(recordedEndFrame_, clampedEnd);
    }
}

void Voice::writeStoppingContinuationFrame(double recordInputLeft,
                                           double recordInputRight,
                                           double effectiveBufferKeepGain,
                                           double effectiveInputWriteGain,
                                           bool stoppingWrite,
                                           bool stoppingGapPendingBeforeConsume) noexcept {
    const bool stoppingGapPending =
        stoppingWriteState_.pendingGapReadIndex < stoppingWriteState_.pendingGapCount;
    if (!stoppingWrite || !stoppingWriteState_.cursorActive
        || stoppingGapPendingBeforeConsume || stoppingGapPending) {
        return;
    }

    const std::uint32_t writeIndex = stoppingWriteState_.cursorFrame;
    if (writeIndex < bufferFrames_) {
        const StereoFrame writeFrame = RecordingMixer::mixFrame(bufferLeft_[writeIndex],
                                                                bufferRight_[writeIndex],
                                                                recordInputLeft,
                                                                recordInputRight,
                                                                effectiveBufferKeepGain,
                                                                effectiveInputWriteGain);
        bufferLeft_[writeIndex] = writeFrame.left;
        bufferRight_[writeIndex] = writeFrame.right;
        hasRecordedWrite_ = true;
        recordedStartFrame_ = std::min(recordedStartFrame_, writeIndex);
        recordedEndFrame_ = std::max(recordedEndFrame_,
                                     std::min<std::uint32_t>(writeIndex + 1, bufferFrames_));
    }

    if (stoppingWriteState_.isPrepend) {
        if (stoppingWriteState_.cursorFrame == 0) {
            stoppingWriteState_.cursorActive = false;
        } else {
            --stoppingWriteState_.cursorFrame;
        }
        return;
    }

    if (stoppingWriteState_.cursorFrame + 1 >= bufferFrames_) {
        stoppingWriteState_.cursorActive = false;
    } else {
        ++stoppingWriteState_.cursorFrame;
    }
}

void Voice::beginStoppingWriteAtReadPhase(double readPhaseFrames,
                                          bool prependDirection) noexcept {
    if (bufferFrames_ == 0) {
        stoppingWriteState_.cursorFrame = 0;
        return;
    }

    const double loopStart = static_cast<double>(loopStartFrame_);
    const double loopEnd = static_cast<double>(loopEndFrame_);
    const double loopLength = loopEnd - loopStart;
    const double direction = prependDirection ? -1.0 : 1.0;
    // At stop boundary, continue manual stopping writes from the boundary-
    // adjacent slot (N-1 for forward, N+1 for reverse). The write-offset gap
    // itself is queued and filled deterministically over the next frames.
    const double boundaryAdjacentPhase = readPhaseFrames - direction;
    if (loopLength > 0.0) {
        // Anchor against loop-range phase, not full allocation phase.
        double wrappedLoopPhase = std::fmod(boundaryAdjacentPhase - loopStart, loopLength);
        if (wrappedLoopPhase < 0.0) {
            wrappedLoopPhase += loopLength;
        }
        const double loopAnchoredWritePhase = loopStart + wrappedLoopPhase;
        stoppingWriteState_.cursorFrame = wrapFrameIndex(loopAnchoredWritePhase, bufferFrames_);
        return;
    }
    stoppingWriteState_.cursorFrame = wrapFrameIndex(boundaryAdjacentPhase, bufferFrames_);
}

bool Voice::beginStoppingWriteFromLastActiveWriteIndex(bool prependDirection) noexcept {
    if (!recordSessionTelemetry_.hasLastActiveWriteIndex || loopEndFrame_ <= loopStartFrame_) {
        return false;
    }

    const std::int64_t loopStart = static_cast<std::int64_t>(loopStartFrame_);
    const std::int64_t loopEnd = static_cast<std::int64_t>(loopEndFrame_);
    const std::int64_t loopLength = loopEnd - loopStart;
    if (loopLength <= 0) {
        return false;
    }

    const std::int64_t direction = prependDirection ? -1 : 1;
    const std::int64_t rawCursor = static_cast<std::int64_t>(recordSessionTelemetry_.lastActiveWriteIndex)
        + (direction * static_cast<std::int64_t>(kTransportWriteOffsetFrames));
    std::int64_t wrapped = (rawCursor - loopStart) % loopLength;
    if (wrapped < 0) {
        wrapped += loopLength;
    }
    stoppingWriteState_.cursorFrame = static_cast<std::uint32_t>(loopStart + wrapped);
    return true;
}

void Voice::queueStoppingWriteGap(bool prependDirection) noexcept {
    if (bufferFrames_ == 0 || loopEndFrame_ <= loopStartFrame_) {
        return;
    }

    const std::int64_t loopStart = static_cast<std::int64_t>(loopStartFrame_);
    const std::int64_t loopEnd = static_cast<std::int64_t>(loopEndFrame_);
    const std::int64_t loopLength = loopEnd - loopStart;
    if (loopLength <= 0) {
        return;
    }

    stoppingWriteState_.pendingGapReadIndex = 0;
    stoppingWriteState_.pendingGapCount = 0;
    const std::int64_t cursor = static_cast<std::int64_t>(stoppingWriteState_.cursorFrame);
    for (std::int64_t step = static_cast<std::int64_t>(kTransportWriteOffsetFrames) - 1; step >= 1; --step) {
        const std::int64_t rawIndex = prependDirection ? (cursor + step) : (cursor - step);
        std::int64_t wrapped = (rawIndex - loopStart) % loopLength;
        if (wrapped < 0) {
            wrapped += loopLength;
        }
        const std::uint32_t writeIndex = static_cast<std::uint32_t>(loopStart + wrapped);
        if (writeIndex < bufferFrames_ && stoppingWriteState_.pendingGapCount < stoppingWriteState_.pendingGapIndices.size()) {
            stoppingWriteState_.pendingGapIndices[stoppingWriteState_.pendingGapCount] = writeIndex;
            ++stoppingWriteState_.pendingGapCount;
        }
    }
}

void Voice::consumePendingStoppingWriteGap(double recordInputLeft,
                                           double recordInputRight,
                                           double effectiveBufferKeepGain,
                                           double effectiveInputWriteGain) noexcept {
    if (stoppingWriteState_.pendingGapReadIndex >= stoppingWriteState_.pendingGapCount) {
        return;
    }

    const std::uint32_t writeIndex = stoppingWriteState_.pendingGapIndices[stoppingWriteState_.pendingGapReadIndex];
    ++stoppingWriteState_.pendingGapReadIndex;
    if (writeIndex >= bufferFrames_) {
        return;
    }

    const StereoFrame writeFrame = RecordingMixer::mixFrame(bufferLeft_[writeIndex],
                                                            bufferRight_[writeIndex],
                                                            recordInputLeft,
                                                            recordInputRight,
                                                            effectiveBufferKeepGain,
                                                            effectiveInputWriteGain);
    bufferLeft_[writeIndex] = writeFrame.left;
    bufferRight_[writeIndex] = writeFrame.right;
    hasRecordedWrite_ = true;
    recordedStartFrame_ = std::min(recordedStartFrame_, writeIndex);
    recordedEndFrame_ = std::max(recordedEndFrame_, std::min<std::uint32_t>(writeIndex + 1, bufferFrames_));
}

void Voice::resetRecordSessionPostProcessTracking() noexcept {
    recordSessionTelemetry_.crossedBoundaryWhileRecording = false;
    recordSessionTelemetry_.directionIsPrepend = false;
    recordSessionTelemetry_.postRollHoldFrames = 0;
    stoppingWriteState_.compensateSpanActive = false;
    stoppingWriteState_.compensateFrames = 0;
    recordSessionTelemetry_.hasLastActiveWriteIndex = false;
    recordSessionTelemetry_.lastActiveWriteIndex = 0;
}

std::uint32_t Voice::calculatePostRollHoldFrames() const noexcept {
    const std::uint64_t holdFrames =
        secondsToFramesRoundedMin1(recordingStateMachine_.postRollDurationSeconds(), sampleRate_);
    return static_cast<std::uint32_t>(
        std::min<std::uint64_t>(holdFrames, std::numeric_limits<std::uint32_t>::max()));
}

void Voice::captureActiveWriteTelemetryAndShadowWrite() noexcept {
    const auto& snapshot = transport_.lastWriteActivitySnapshot();
    if (snapshot.writeIndexCount > 0) {
        recordSessionTelemetry_.hasLastActiveWriteIndex = true;
        recordSessionTelemetry_.lastActiveWriteIndex = snapshot.writeIndices[snapshot.writeIndexCount - 1];
    }
    applyBoundaryShadowWriteFromTransport(snapshot);
}

void Voice::applyBoundaryShadowWriteFromTransport(
    const CoreTransport::WriteActivitySnapshot& snapshot) noexcept {
    if (bufferLeft_ == nullptr || bufferRight_ == nullptr || bufferFrames_ == 0) {
        return;
    }
    if (!recordSessionTelemetry_.crossedBoundaryWhileRecording) {
        return;
    }
    if (loopEndFrame_ <= loopStartFrame_) {
        return;
    }

    std::uint32_t copyFrames = recordSessionTelemetry_.postRollHoldFrames;
    if (copyFrames == 0) {
        copyFrames = calculatePostRollHoldFrames();
    }

    const std::uint32_t loopLength = loopEndFrame_ - loopStartFrame_;
    copyFrames = std::min(copyFrames, loopLength);
    if (copyFrames == 0) {
        return;
    }

    std::uint32_t sourceStart = 0;
    std::uint32_t sourceEnd = 0;
    std::uint32_t destinationStart = 0;
    if (recordSessionTelemetry_.directionIsPrepend) {
        copyFrames = std::min(copyFrames, loopStartFrame_);
        if (copyFrames == 0) {
            return;
        }
        sourceStart = loopEndFrame_ - copyFrames;
        sourceEnd = loopEndFrame_;
        destinationStart = loopStartFrame_ - copyFrames;
    } else {
        if (loopEndFrame_ >= bufferFrames_) {
            return;
        }
        copyFrames = std::min(copyFrames, bufferFrames_ - loopEndFrame_);
        if (copyFrames == 0) {
            return;
        }
        sourceStart = loopStartFrame_;
        sourceEnd = loopStartFrame_ + copyFrames;
        destinationStart = loopEndFrame_;
    }

    bool mirroredAny = false;
    for (std::uint32_t i = 0; i < snapshot.writeIndexCount; ++i) {
        const std::uint32_t sourceIndex = snapshot.writeIndices[i];
        if (sourceIndex < sourceStart || sourceIndex >= sourceEnd) {
            continue;
        }
        const std::uint32_t destinationIndex = destinationStart + (sourceIndex - sourceStart);
        if (destinationIndex >= bufferFrames_) {
            continue;
        }
        bufferLeft_[destinationIndex] = bufferLeft_[sourceIndex];
        bufferRight_[destinationIndex] = bufferRight_[sourceIndex];
        recordedStartFrame_ = std::min(recordedStartFrame_, destinationIndex);
        recordedEndFrame_ = std::max(recordedEndFrame_,
                                     std::min<std::uint32_t>(destinationIndex + 1u, bufferFrames_));
        mirroredAny = true;
    }

    if (mirroredAny) {
        hasRecordedWrite_ = true;
    }
}

void Voice::refreshPostStageBypassFlags() noexcept {
    const bool nextHpfBypass = std::abs(postHpfCutoffHz_ - kDefaultPostHpfCutoffHz) <= kPostFilterBypassEpsilon
        && std::abs(postHpfQ_ - kSqrtHalf) <= kPostFilterBypassEpsilon;
    const bool nextLpfBypass = std::abs(postLpfCutoffHz_ - kDefaultPostLpfCutoffHz) <= kPostFilterBypassEpsilon
        && std::abs(postLpfQ_ - kSqrtHalf) <= kPostFilterBypassEpsilon;

    if (nextHpfBypass != postHpfBypass_ || nextLpfBypass != postLpfBypass_) {
        resetPostBiquads();
    }

    postHpfBypass_ = nextHpfBypass;
    postLpfBypass_ = nextLpfBypass;
}

void Voice::updatePostHpfCoefficients() noexcept {
    const double q = clampPostFilterQ(postHpfQ_);
    const double cutoff = clampPostFilterCutoffHz(postHpfCutoffHz_);
    const double omega = 2.0 * kPi * cutoff / sampleRate_;
    const double cosOmega = std::cos(omega);
    const double sinOmega = std::sin(omega);
    const double alpha = sinOmega / (2.0 * q);
    const double a0 = 1.0 + alpha;

    const double b0 = ((1.0 + cosOmega) * 0.5) / a0;
    const double b1 = (-(1.0 + cosOmega)) / a0;
    const double b2 = ((1.0 + cosOmega) * 0.5) / a0;
    const double a1 = (-2.0 * cosOmega) / a0;
    const double a2 = (1.0 - alpha) / a0;
    postHpfStage1_.b0 = b0;
    postHpfStage1_.b1 = b1;
    postHpfStage1_.b2 = b2;
    postHpfStage1_.a1 = a1;
    postHpfStage1_.a2 = a2;
    postHpfStage2_.b0 = b0;
    postHpfStage2_.b1 = b1;
    postHpfStage2_.b2 = b2;
    postHpfStage2_.a1 = a1;
    postHpfStage2_.a2 = a2;
}

void Voice::updatePostLpfCoefficients() noexcept {
    const double q = clampPostFilterQ(postLpfQ_);
    const double cutoff = clampPostFilterCutoffHz(postLpfCutoffHz_);
    const double omega = 2.0 * kPi * cutoff / sampleRate_;
    const double cosOmega = std::cos(omega);
    const double sinOmega = std::sin(omega);
    const double alpha = sinOmega / (2.0 * q);
    const double a0 = 1.0 + alpha;

    const double b0 = ((1.0 - cosOmega) * 0.5) / a0;
    const double b1 = (1.0 - cosOmega) / a0;
    const double b2 = ((1.0 - cosOmega) * 0.5) / a0;
    const double a1 = (-2.0 * cosOmega) / a0;
    const double a2 = (1.0 - alpha) / a0;
    postLpfStage1_.b0 = b0;
    postLpfStage1_.b1 = b1;
    postLpfStage1_.b2 = b2;
    postLpfStage1_.a1 = a1;
    postLpfStage1_.a2 = a2;
    postLpfStage2_.b0 = b0;
    postLpfStage2_.b1 = b1;
    postLpfStage2_.b2 = b2;
    postLpfStage2_.a1 = a1;
    postLpfStage2_.a2 = a2;
}

}  // namespace oooo
