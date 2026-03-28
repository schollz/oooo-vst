#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

#include "oooo/CommonTypes.h"
#include "oooo/CoreTransport.h"
#include "oooo/EventTypes.h"
#include "oooo/LinearSmoother.h"
#include "oooo/ParameterRanges.h"
#include "oooo/RecordingMixer.h"
#include "oooo/RecordingStateMachine.h"
#include "oooo/Result.h"
#include "oooo/Scheduler.h"
#include "oooo/StereoSvfStage.h"
#include "oooo/StereoTapeStage.h"

namespace oooo {

class Voice final {
public:
    enum class NoteHeadStartMode : std::uint8_t {
        LoopStart = 0,
        LastNoteHead = 1
    };

    struct NoteAdsr {
        Seconds attackSeconds = 0.005;
        Seconds decaySeconds = 0.050;
        double sustainLevel = 1.0;
        Seconds releaseSeconds = 0.100;
    };

    struct NotePlaybackParams {
        NoteAdsr adsr {};
        NoteHeadStartMode startMode = NoteHeadStartMode::LastNoteHead;
        double noteStartPercent = 0.0;
        double resetEverySeconds = 0.0;
        double resetToPercent = 0.0;
    };

    enum class TapeStopMode : std::uint8_t {
        Off = 0,
        Start = 1,
        Stop = 2,
        StartStop = 3
    };

    enum class PlayheadKind : std::uint8_t {
        TransportActive = 0,
        TransportInactive = 1,
        Note = 2
    };

    struct PlayheadSnapshot {
        PlayheadKind kind = PlayheadKind::TransportActive;
        HeadState state = HeadState::Stopped;
        Seconds positionSeconds = 0.0;
        double normalizedPosition = 0.0;
        double playbackRate = 0.0;
        double envelopeLevel = 0.0;
        std::uint8_t midiNote = 0;
        bool releasing = false;
    };

    struct Configuration {
        Seconds sampleRate = 48000.0;
        AudioSample* bufferLeft = nullptr;
        AudioSample* bufferRight = nullptr;
        std::uint32_t bufferFrames = 0;
        std::uint32_t loopStartFrame = 0;
        std::uint32_t loopEndFrame = 0;
        Seconds crossfadeTimeSeconds = 0.01;
        VoiceId voiceId {};
    };

    struct ProcessContext {
        const AudioSample* inputLeft = nullptr;
        const AudioSample* inputRight = nullptr;
        const AudioSample* recordMixLeft = nullptr;
        const AudioSample* recordMixRight = nullptr;
        AudioSample* outputLeft = nullptr;
        AudioSample* outputRight = nullptr;
        AudioSample* sendReverbLeft = nullptr;
        AudioSample* sendReverbRight = nullptr;
        AudioSample* sendBus1Left = nullptr;
        AudioSample* sendBus1Right = nullptr;
        AudioSample* sendBus2Left = nullptr;
        AudioSample* sendBus2Right = nullptr;
        AudioSample* sendBus3Left = nullptr;
        AudioSample* sendBus3Right = nullptr;
        std::uint32_t numFrames = 0;
    };

    Voice();

    Status initialize(const Configuration& config) noexcept;
    void setScheduler(Scheduler* scheduler) noexcept;
    void setTimelineStartSample(std::uint64_t absoluteSampleTime) noexcept;

    void setPlaybackEnabled(bool enabled) noexcept;
    void setRecordEnabled(bool enabled) noexcept;
    void setLoopEnabled(bool enabled) noexcept;
    [[nodiscard]] bool isPlaybackEnabled() const noexcept;
    [[nodiscard]] bool isRecordEnabled() const noexcept;

    void setPlaybackRate(double playbackRate) noexcept;
    void setBasePlaybackRate(double basePlaybackRate) noexcept;
    [[nodiscard]] double basePlaybackRate() const noexcept;
    void setTapeStopMode(TapeStopMode mode) noexcept;
    void setNotePlaybackParams(const NotePlaybackParams& params) noexcept;
    [[nodiscard]] NotePlaybackParams notePlaybackParams() const noexcept;
    Status noteOn(std::uint8_t midiNote, std::uint8_t velocity = 127) noexcept;
    Status noteOff(std::uint8_t midiNote) noexcept;
    void setBufferKeepGain(double bufferKeepGain) noexcept;
    void setInputWriteGain(double inputWriteGain) noexcept;

    void setPlaybackRateSlewTime(Seconds slewTimeSeconds) noexcept;
    void setBufferKeepGainSlewTime(Seconds slewTimeSeconds) noexcept;
    void setInputWriteGainSlewTime(Seconds slewTimeSeconds) noexcept;
    void setCrossfadeTimeSeconds(Seconds crossfadeTimeSeconds) noexcept;
    void setPostRollDurationSeconds(Seconds postRollDurationSeconds) noexcept;
    void setPostOutputGainSlewTime(Seconds slewTimeSeconds) noexcept;
    void setPostPanSlewTime(Seconds slewTimeSeconds) noexcept;
    void setFilterControlSlewTime(Seconds slewTimeSeconds) noexcept;
    void setSendSlewTime(Seconds slewTimeSeconds) noexcept;

    void setPostOutputGain(double postOutputGain) noexcept;
    void setPostGain(double postGain) noexcept;
    void setPostPanPosition(double panPosition) noexcept;
    void setPostHpfCutoffHz(double cutoffHz) noexcept;
    void setPostHpfQ(double q) noexcept;
    void setPostLpfCutoffHz(double cutoffHz) noexcept;
    void setPostLpfQ(double q) noexcept;
    [[nodiscard]] double postHpfCutoffHz() const noexcept;
    [[nodiscard]] double postHpfQ() const noexcept;
    [[nodiscard]] double postLpfCutoffHz() const noexcept;
    [[nodiscard]] double postLpfQ() const noexcept;
    [[nodiscard]] double postPanCurrent() const noexcept;
    [[nodiscard]] double postPanTarget() const noexcept;
    [[nodiscard]] double postOutputGainCurrent() const noexcept;
    [[nodiscard]] double postOutputGainTarget() const noexcept;

    void setSendReverb(double sendReverb) noexcept;
    void setSendBus1(double sendBus1) noexcept;
    void setSendBus2(double sendBus2) noexcept;
    void setSendBus3(double sendBus3) noexcept;

    void setRecordMode(RecordMode recordMode) noexcept;
    Status setRecordOnceSpanFrames(std::uint64_t frames) noexcept;
    void cutToPositionAndRate(Seconds targetPositionSeconds, double newHeadPlaybackRate) noexcept;
    Status cutToNormalizedPosition(Seconds normalizedPosition) noexcept;
    Status setLoopBoundariesFrames(std::uint32_t loopStartFrame, std::uint32_t loopEndFrame) noexcept;
    Status loadAudioData(const AudioSample* sourceLeft,
                         const AudioSample* sourceRight,
                         std::uint32_t sourceFrames) noexcept;
    Status clearAudioData() noexcept;
    [[nodiscard]] Seconds activeHeadPositionSeconds() const noexcept;
    [[nodiscard]] Seconds inactiveHeadPositionSeconds() const noexcept;
    [[nodiscard]] Seconds displayHeadPositionSeconds() const noexcept;
    [[nodiscard]] double activeHeadPlaybackRate() const noexcept;
    [[nodiscard]] double inactiveHeadPlaybackRate() const noexcept;
    [[nodiscard]] std::vector<PlayheadSnapshot> getPlayheadSnapshots() const;
    [[nodiscard]] bool isActiveHeadFadingOut() const noexcept;
    [[nodiscard]] std::uint32_t bufferFrames() const noexcept;
    [[nodiscard]] std::uint32_t loopStartFrame() const noexcept;
    [[nodiscard]] std::uint32_t loopEndFrame() const noexcept;
    [[nodiscard]] std::uint32_t recordedStartFrame() const noexcept;
    [[nodiscard]] std::uint32_t recordedEndFrame() const noexcept;
    [[nodiscard]] bool hasRecordedReferenceSpan() const noexcept;
    [[nodiscard]] std::uint32_t recordedReferenceStartFrame() const noexcept;
    [[nodiscard]] std::uint32_t recordedReferenceEndFrame() const noexcept;
    [[nodiscard]] std::uint64_t wrapCount() const noexcept;

    void prepareStages(Seconds sampleRate) noexcept;
    StereoSvfStage& preFilterStage() noexcept;
    StereoSvfStage& postFilterStage() noexcept;
    const StereoSvfStage& preFilterStage() const noexcept;
    const StereoSvfStage& postFilterStage() const noexcept;
    StereoTapeStage& tapeStage() noexcept;
    const StereoTapeStage& tapeStage() const noexcept;

    Status processBlock(const ProcessContext& context) noexcept;

private:
    enum class NoteEnvelopeStage : std::uint8_t {
        Inactive = 0,
        Attack = 1,
        Decay = 2,
        Sustain = 3,
        Release = 4
    };

    struct NoteHead {
        bool active = false;
        std::uint8_t midiNote = 0;
        double phaseFrames = 0.0;
        double noteMultiplier = 1.0;
        NoteEnvelopeStage stage = NoteEnvelopeStage::Inactive;
        double envelopeLevel = 0.0;
        double stageStartLevel = 0.0;
        Seconds stageElapsedSeconds = 0.0;
        bool boundaryCrossfadeActive = false;
        double boundaryOutgoingPhaseFrames = 0.0;
        double boundaryFadeValue = 1.0;
        double boundaryFadeIncrement = 1.0;
    };

    struct BiquadChannelState {
        double x1 = 0.0;
        double x2 = 0.0;
        double y1 = 0.0;
        double y2 = 0.0;
    };

    struct StereoBiquad {
        double b0 = 1.0;
        double b1 = 0.0;
        double b2 = 0.0;
        double a1 = 0.0;
        double a2 = 0.0;
        BiquadChannelState left {};
        BiquadChannelState right {};
    };

    struct StoppingWriteState {
        bool cursorActive = false;
        bool isPrepend = false;
        std::uint32_t cursorFrame = 0;
        std::array<std::uint32_t, 8> pendingGapIndices {};
        std::uint32_t pendingGapReadIndex = 0;
        std::uint32_t pendingGapCount = 0;
        bool compensateSpanActive = false;
        std::uint32_t compensateFrames = 0;
    };

    struct RecordSessionTelemetry {
        bool crossedBoundaryWhileRecording = false;
        bool directionIsPrepend = false;
        std::uint32_t postRollHoldFrames = 0;
        bool hasLastActiveWriteIndex = false;
        std::uint32_t lastActiveWriteIndex = 0;
    };

    void updateTransportMode() noexcept;
    void updatePostHpfCoefficients() noexcept;
    void updatePostLpfCoefficients() noexcept;
    void refreshPostStageBypassFlags() noexcept;
    void resetPostBiquads() noexcept;
    void resetStoppingWriteState(std::uint32_t cursorFrame) noexcept;
    void beginBoundaryStoppingWrite(const RecordingFrameDecision& recordDecision,
                                    double phaseBeforeFrame) noexcept;
    void applyStoppingCompensationIfNeeded(bool stoppingWrite) noexcept;
    void writeStoppingContinuationFrame(double recordInputLeft,
                                        double recordInputRight,
                                        double effectiveBufferKeepGain,
                                        double effectiveInputWriteGain,
                                        bool stoppingWrite,
                                        bool stoppingGapPendingBeforeConsume) noexcept;
    void beginStoppingWriteAtReadPhase(double readPhaseFrames,
                                       bool prependDirection) noexcept;
    [[nodiscard]] bool beginStoppingWriteFromLastActiveWriteIndex(bool prependDirection) noexcept;
    void queueStoppingWriteGap(bool prependDirection) noexcept;
    void consumePendingStoppingWriteGap(double recordInputLeft,
                                        double recordInputRight,
                                        double effectiveBufferKeepGain,
                                        double effectiveInputWriteGain) noexcept;
    void resetRecordSessionPostProcessTracking() noexcept;
    void captureActiveWriteTelemetryAndShadowWrite() noexcept;
    void applyBoundaryShadowWriteFromTransport(const CoreTransport::WriteActivitySnapshot& snapshot) noexcept;
    [[nodiscard]] std::uint32_t calculatePostRollHoldFrames() const noexcept;
    double clampPostFilterCutoffHz(double cutoffHz) const noexcept;
    static double clampPostFilterQ(double q) noexcept;
    static double processBiquadOne(BiquadChannelState& state,
                                   const StereoBiquad& biquad,
                                   double input) noexcept;
    void emitEvent(EventType eventType, std::uint32_t sampleOffsetInBlock) noexcept;
    void emitRecordStateTransitions(RecordState previousState,
                                    RecordState currentState,
                                    std::uint32_t sampleOffsetInBlock,
                                    bool boundaryCapturedThisFrame) noexcept;
    [[nodiscard]] bool detectWrap(double previousPhase, double currentPhase, double effectivePlaybackRate) const noexcept;
    [[nodiscard]] double wrapToLoopRange(double phaseFrames) const noexcept;
    [[nodiscard]] double normalizeHeadPosition(double phaseFrames) const noexcept;
    [[nodiscard]] double startPhaseForMode(double currentLoopRate) const noexcept;
    [[nodiscard]] double randomPercentUpTo(double maxPercent) noexcept;
    [[nodiscard]] static std::uint32_t wrapFrameIndex(double framePosition, std::uint32_t bufferFrames) noexcept;
    [[nodiscard]] static double readHermiteAtPhase(const AudioSample* channelBuffer,
                                                   std::uint32_t bufferFrames,
                                                   double phaseFrames) noexcept;
    [[nodiscard]] double effectiveLoopPlaybackRate() const noexcept;
    [[nodiscard]] bool tapeStopModeIncludesStart() const noexcept;
    [[nodiscard]] bool tapeStopModeIncludesStop() const noexcept;
    void resetTapeStopRamp(double factor) noexcept;
    void startTapeStopRamp(double startFactor, double targetFactor) noexcept;
    [[nodiscard]] double advanceTapeStopFactor() noexcept;
    [[nodiscard]] static double composeNotePlaybackRate(double loopPlaybackRate,
                                                        double noteMultiplier) noexcept;
    void beginAttack(NoteHead& head) noexcept;
    void beginDecay(NoteHead& head) noexcept;
    void beginSustain(NoteHead& head) noexcept;
    void beginRelease(NoteHead& head) noexcept;
    void activateNoteHead(std::uint8_t midiNote) noexcept;
    void deactivate(NoteHead& head) noexcept;
    void clearAllNoteHeads() noexcept;
    [[nodiscard]] double stepEnvelope(NoteHead& head, Seconds dtSeconds) noexcept;
    [[nodiscard]] double noteBoundaryFadeIncrementForRate(double effectiveRate) const noexcept;
    void advanceNotePhase(NoteHead& head, double effectiveRate) noexcept;
    void processNoteHeadsFrame(double currentLoopRate, double* sumLeft, double* sumRight) noexcept;
    [[nodiscard]] static HeadState noteStageToHeadState(NoteEnvelopeStage stage) noexcept;
    [[nodiscard]] std::uint64_t noteResetIntervalSamples() const noexcept;
    void resetNoteResetCounterOnPlaybackStart() noexcept;
    void recomputeNoteResetNextTriggerFromElapsed() noexcept;
    void processTransportPeriodicReset(double currentLoopRate) noexcept;

    CoreTransport transport_ {};
    RecordingStateMachine recordingStateMachine_ {};
    StereoSvfStage preFilter_ {};
    StereoSvfStage postFilter_ {};
    StereoBiquad postHpfStage1_ {};
    StereoBiquad postHpfStage2_ {};
    StereoBiquad postLpfStage1_ {};
    StereoBiquad postLpfStage2_ {};
    StereoTapeStage tape_ {};

    Scheduler* scheduler_ = nullptr;

    AudioSample* bufferLeft_ = nullptr;
    AudioSample* bufferRight_ = nullptr;
    std::uint32_t bufferFrames_ = 0;
    std::uint32_t loopStartFrame_ = 0;
    std::uint32_t loopEndFrame_ = 0;
    std::uint32_t recordedStartFrame_ = 0;
    std::uint32_t recordedEndFrame_ = 0;
    bool hasRecordedReferenceSpan_ = false;
    std::uint32_t recordedReferenceStartFrame_ = 0;
    std::uint32_t recordedReferenceEndFrame_ = 0;
    bool hasRecordedWrite_ = false;
    StoppingWriteState stoppingWriteState_ {};
    RecordSessionTelemetry recordSessionTelemetry_ {};

    VoiceId voiceId_ {};
    std::uint64_t absoluteSampleTime_ = 0;

    bool initialized_ = false;
    bool playbackEnabled_ = false;
    bool recordEnabled_ = false;
    bool pendingRecordModeTransitionEvent_ = false;
    std::unique_ptr<std::atomic<std::uint64_t>> wrapCount_ {std::make_unique<std::atomic<std::uint64_t>>(0)};

    double postOutputGain_ = 1.0;
    double postPanPosition_ = 0.0;
    double sendBus1_ = 0.0;
    double sendBus2_ = 0.0;
    double sendBus3_ = 0.0;
    double postHpfCutoffHz_ = 10.0;
    double postHpfQ_ = 0.7071067811865476;
    double postLpfCutoffHz_ = 18000.0;
    double postLpfQ_ = 0.7071067811865476;
    bool postHpfBypass_ = true;
    bool postLpfBypass_ = true;

    double sampleRate_ = 48000.0;
    double userPlaybackRate_ = 1.0;
    double basePlaybackRate_ = 1.0;
    double noteWrapCrossfadeTimeSeconds_ = 0.01;
    TapeStopMode tapeStopMode_ = TapeStopMode::Off;
    double tapeStopFactor_ = 1.0;
    double tapeStopRampProgress_ = 1.0;
    double tapeStopRampProgressStep_ = 1.0;
    double tapeStopRampStartLog_ = 0.0;
    double tapeStopRampDeltaLog_ = 0.0;
    double tapeStopRampTargetFactor_ = 1.0;
    bool tapeStopRampActive_ = false;
    NotePlaybackParams notePlaybackParams_ {};
    std::array<NoteHead, 128> noteHeads_ {};
    std::vector<std::uint8_t> activeNoteIndices_ {};
    std::array<std::int16_t, 128> noteHeadActiveIndexByMidi_ {};
    bool hasLastNoteHeadPhase_ = false;
    double lastNoteHeadPhaseFrames_ = 0.0;
    std::uint32_t noteStartRandomState_ = 1u;
    std::uint64_t noteResetElapsedSamples_ = 0;
    std::uint64_t noteResetNextTriggerSamples_ = 0;

    LinearSmoother playbackRateSmoother_ {};
    LinearSmoother bufferKeepGainSmoother_ {};
    LinearSmoother inputWriteGainSmoother_ {};
    LinearSmoother postOutputGainSmoother_ {};
    LinearSmoother postPanSmoother_ {};
    LinearSmoother sendBus1Smoother_ {};
    LinearSmoother sendBus2Smoother_ {};
    LinearSmoother sendBus3Smoother_ {};
    std::uint64_t nextDebugHeadLogSampleTime_ = 0;

};

}  // namespace oooo
