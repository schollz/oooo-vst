#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "oooo/CommonTypes.h"
#include "oooo/EventTypes.h"
#include "oooo/FxBus.h"
#include "oooo/LinearSmoother.h"
#include "oooo/LoopEditing.h"
#include "oooo/RecordingStateMachine.h"
#include "oooo/Result.h"
#include "oooo/RoutingMatrix.h"
#include "oooo/Scheduler.h"
#include "oooo/Voice.h"
#include "oooo/VoiceRegistry.h"

namespace oooo {

class Engine final {
public:
    using LoopHandle = VoiceHandle;

    enum class NoteHeadStartMode : std::uint8_t {
        LoopStart = 0,
        LastNoteHead = 1
    };

    enum class TapeStopMode : std::uint8_t {
        Off = 0,
        Start = 1,
        Stop = 2,
        StartStop = 3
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

    struct Configuration {
        Seconds sampleRate = 48000.0;
        std::uint32_t maxVoices = 0;
        std::uint32_t maxBlockFrames = 0;
    };

    struct VoiceConfiguration {
        AudioSample* bufferLeft = nullptr;
        AudioSample* bufferRight = nullptr;
        std::uint32_t bufferFrames = 0;
        std::uint32_t loopStartFrame = 0;
        std::uint32_t loopEndFrame = 0;
        Seconds crossfadeTimeSeconds = 0.01;
    };

    struct LoopConfiguration {
        AudioSample* bufferLeft = nullptr;
        AudioSample* bufferRight = nullptr;
        std::uint32_t bufferFrames = 0;
        Seconds initialLengthSeconds = 0.0;
        Seconds crossfadeTimeSeconds = 0.01;
        double mainInputLeftGain = 1.0;
        double mainInputRightGain = 1.0;
        double inputWriteGain = 1.0;
        double bufferKeepGain = 1.0;
        Seconds initialStartSeconds = 0.0;
        NotePlaybackParams notePlaybackParams {};
        TapeStopMode tapeStopMode = TapeStopMode::Off;
    };

    struct PanUpdate {
        double position = 0.0;
        Seconds lagTimeSeconds = 0.0;
    };

    struct VolumeUpdate {
        double db = 0.0;
        Seconds lagTimeSeconds = 0.0;
    };

    struct LoopParamsDelta {
        std::optional<double> mainInputLeftGain {};
        std::optional<double> mainInputRightGain {};
        std::optional<double> inputWriteGain {};
        std::optional<double> bufferKeepGain {};
        std::optional<PanUpdate> pan {};
        std::optional<VolumeUpdate> volume {};
        std::optional<NotePlaybackParams> notePlaybackParams {};
        std::optional<TapeStopMode> tapeStopMode {};
    };

    enum class LoopCommand : std::uint8_t {
        TogglePlayback = 0,
        ToggleRecording = 1,
        StartPlayback = 2,
        StopPlayback = 3,
        StartRecording = 4,
        StopRecording = 5
    };

    struct LoopSnapshot {
        bool isPlaying = false;
        bool isRecording = false;
        Seconds positionSeconds = 0.0;
        Seconds loopLengthSeconds = 0.0;
        Seconds allocationLengthSeconds = 0.0;
        double normalizedHeadPosition = 0.0;
        Seconds recordedReferenceStartSeconds = 0.0;
        Seconds recordedReferenceEndSeconds = 0.0;
        double normalizedRecordedHeadPosition = 0.0;
        // basePlaybackRate carries source sample-rate normalization.
        // Effective loop/note rates remain multiplicative on top of this base.
        double basePlaybackRate = 1.0;
        double playbackRate = 1.0;
        double postPanCurrent = 0.0;
        double postPanTarget = 0.0;
        double postVolumeCurrentDb = 0.0;
        double postVolumeTargetDb = 0.0;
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

    struct DeinterleavedProcessContext {
        const AudioSample* inputLeft = nullptr;
        const AudioSample* inputRight = nullptr;
        AudioSample* outputLeft = nullptr;
        AudioSample* outputRight = nullptr;
        std::uint32_t numFrames = 0;
    };

    struct InterleavedProcessContext {
        const AudioSample* inputInterleaved = nullptr;
        AudioSample* outputInterleaved = nullptr;
        std::uint32_t numFrames = 0;
    };

    struct LoopBoundaries {
        Seconds startSeconds = 0.0;
        Seconds endSeconds = 0.0;
    };

    struct NormalizedRecordedLoopBoundaries {
        double start = 0.0;
        double end = 1.0;
    };

    struct LoopAudioData {
        const AudioSample* left = nullptr;
        const AudioSample* right = nullptr;
        std::uint32_t frames = 0;
        Seconds sourceSampleRate = 0.0;
    };

    struct LoopDumpMetadata {
        std::uint32_t loopStartFrame = 0;
        std::uint32_t loopEndFrame = 0;
        std::uint32_t recordedStartFrame = 0;
        std::uint32_t recordedEndFrame = 0;
        std::uint32_t sampleRateHz = 0;
        std::uint32_t sourceSampleRateHz = 0;
    };

    struct LoopDumpData {
        const AudioSample* left = nullptr;
        const AudioSample* right = nullptr;
        std::uint32_t frames = 0;
        LoopDumpMetadata metadata {};
    };

    Engine() = default;

    Status initialize(const Configuration& config) noexcept;

    [[nodiscard]] Result<LoopHandle> createLoop(const LoopConfiguration& config) noexcept;
    Status destroyLoop(LoopHandle handle) noexcept;
    Status clearLoopAudio(LoopHandle handle) noexcept;
    Status updateLoop(LoopHandle handle, const LoopParamsDelta& delta) noexcept;
    Status commandLoop(LoopHandle handle, LoopCommand command) noexcept;
    [[nodiscard]] Result<LoopSnapshot> getLoopSnapshot(LoopHandle handle) const noexcept;
    Status noteOn(LoopHandle handle, std::uint8_t midiNote, std::uint8_t velocity = 127) noexcept;
    Status noteOff(LoopHandle handle, std::uint8_t midiNote) noexcept;
    [[nodiscard]] Result<std::vector<PlayheadSnapshot>> getLoopPlayheads(LoopHandle handle) const noexcept;
    [[nodiscard]] Result<std::uint64_t> getLoopWrapCount(LoopHandle handle) const noexcept;

    [[nodiscard]] Result<VoiceHandle> createVoice(const VoiceConfiguration& config) noexcept;
    Status destroyVoice(VoiceHandle handle) noexcept;
    [[nodiscard]] Result<std::uint32_t> activeVoiceCount() const noexcept;

    Status setPlaybackEnabled(VoiceHandle handle, bool enabled) noexcept;
    Status setRecordEnabled(VoiceHandle handle, bool enabled) noexcept;
    [[nodiscard]] Result<bool> getPlaybackEnabled(VoiceHandle handle) const noexcept;
    [[nodiscard]] Result<bool> getRecordEnabled(VoiceHandle handle) const noexcept;
    [[nodiscard]] Result<bool> getPlaybackMode(VoiceHandle handle) const noexcept;
    [[nodiscard]] Result<bool> getRecordingMode(VoiceHandle handle) const noexcept;
    Status pressPlay(VoiceHandle handle) noexcept;
    Status pressRecord(VoiceHandle handle) noexcept;
    Status setRecordMode(VoiceHandle handle, RecordMode mode) noexcept;
    Status setRecordOnceSpanFrames(VoiceHandle handle, std::uint64_t frames) noexcept;
    Status setLoopEnabled(VoiceHandle handle, bool enabled) noexcept;

    Status setPlaybackRate(VoiceHandle handle, double playbackRate) noexcept;
    Status setTapeBias(VoiceHandle handle, double tapeBias) noexcept;
    Status setTapePregain(VoiceHandle handle, double tapePregain) noexcept;
    Status setTapeBassFrequency(VoiceHandle handle, double tapeBassFrequencyHz) noexcept;
    Status setTapeBassBoost(VoiceHandle handle, double tapeBassBoostDb) noexcept;
    Status setTapeBassQ(VoiceHandle handle, double tapeBassQ) noexcept;
    [[nodiscard]] Result<double> getTapeBias(VoiceHandle handle) const noexcept;
    [[nodiscard]] Result<double> getTapePregain(VoiceHandle handle) const noexcept;
    [[nodiscard]] Result<double> getTapeBassFrequency(VoiceHandle handle) const noexcept;
    [[nodiscard]] Result<double> getTapeBassBoost(VoiceHandle handle) const noexcept;
    [[nodiscard]] Result<double> getTapeBassQ(VoiceHandle handle) const noexcept;
    Status setBufferKeepGain(VoiceHandle handle, double bufferKeepGain) noexcept;
    Status setInputWriteGain(VoiceHandle handle, double inputWriteGain) noexcept;
    Status setPlaybackRateSlewTime(VoiceHandle handle, Seconds slewTimeSeconds) noexcept;
    Status setBufferKeepGainSlewTime(VoiceHandle handle, Seconds slewTimeSeconds) noexcept;
    Status setInputWriteGainSlewTime(VoiceHandle handle, Seconds slewTimeSeconds) noexcept;
    Status setCrossfadeTimeSeconds(VoiceHandle handle, Seconds crossfadeTimeSeconds) noexcept;
    Status setPostRollDurationSeconds(VoiceHandle handle, Seconds postRollDurationSeconds) noexcept;
    Status setPostOutputGainSlewTime(VoiceHandle handle, Seconds slewTimeSeconds) noexcept;
    Status setPostPanSlewTime(VoiceHandle handle, Seconds slewTimeSeconds) noexcept;
    Status setFilterControlSlewTime(VoiceHandle handle, Seconds slewTimeSeconds) noexcept;
    Status setSendSlewTime(VoiceHandle handle, Seconds slewTimeSeconds) noexcept;

    Status setPostOutputGain(VoiceHandle handle, double postOutputGain) noexcept;
    Status setPostGain(VoiceHandle handle, double postGain) noexcept;
    Status setPostPanPosition(VoiceHandle handle, double postPanPosition) noexcept;
    Status setPostHighpassCutoffHz(VoiceHandle handle, double cutoffHz) noexcept;
    Status setPostHighpassQ(VoiceHandle handle, double q) noexcept;
    Status setPostLowpassCutoffHz(VoiceHandle handle, double cutoffHz) noexcept;
    Status setPostLowpassQ(VoiceHandle handle, double q) noexcept;
    [[nodiscard]] Result<double> getPostHighpassCutoffHz(VoiceHandle handle) const noexcept;
    [[nodiscard]] Result<double> getPostHighpassQ(VoiceHandle handle) const noexcept;
    [[nodiscard]] Result<double> getPostLowpassCutoffHz(VoiceHandle handle) const noexcept;
    [[nodiscard]] Result<double> getPostLowpassQ(VoiceHandle handle) const noexcept;
    Status setPan(VoiceHandle handle, double panPosition, Seconds lagTimeSeconds) noexcept;
    Status setVolume(VoiceHandle handle, double volumeDb, Seconds lagTimeSeconds) noexcept;

    Status setSendBus1(VoiceHandle handle, double sendBus1) noexcept;
    Status setSendBus2(VoiceHandle handle, double sendBus2) noexcept;
    Status setSendBus3(VoiceHandle handle, double sendBus3) noexcept;
    Status setSendReverb(VoiceHandle handle, double sendReverb) noexcept;
    [[nodiscard]] Result<ControlValue> getSendBus1(VoiceHandle handle) const noexcept;
    [[nodiscard]] Result<ControlValue> getSendBus2(VoiceHandle handle) const noexcept;
    [[nodiscard]] Result<ControlValue> getSendBus3(VoiceHandle handle) const noexcept;

    Status setInputDb(double inputDb) noexcept;
    Status setDryDb(double dryDb) noexcept;
    Status setWetDb(double wetDb) noexcept;
    Status setInputDbLagTime(Seconds lagTimeSeconds) noexcept;
    Status setDryDbLagTime(Seconds lagTimeSeconds) noexcept;
    Status setWetDbLagTime(Seconds lagTimeSeconds) noexcept;
    Status setReverbPredelayMs(double predelayMs) noexcept;
    Status setReverbPredelayLagTime(Seconds lagTimeSeconds) noexcept;
    Status setReverbInputAmountPercent(double inputAmountPercent) noexcept;
    Status setReverbInputAmountLagTime(Seconds lagTimeSeconds) noexcept;
    Status setReverbInputLowpassCutoffHz(double cutoffHz) noexcept;
    Status setReverbInputLowpassLagTime(Seconds lagTimeSeconds) noexcept;
    Status setReverbInputHighpassCutoffHz(double cutoffHz) noexcept;
    Status setReverbInputHighpassLagTime(Seconds lagTimeSeconds) noexcept;
    Status setReverbDampingHz(double dampingHz) noexcept;
    Status setReverbDampingLagTime(Seconds lagTimeSeconds) noexcept;
    Status setReverbModulatorFrequencyHz(double frequencyHz) noexcept;
    Status setReverbModulatorFrequencyLagTime(Seconds lagTimeSeconds) noexcept;
    Status setReverbModulatorDepthMs(double depthMs) noexcept;
    Status setReverbModulatorDepthLagTime(Seconds lagTimeSeconds) noexcept;
    Status setRecordChainEnabled(bool enabled) noexcept;
    [[nodiscard]] Result<ControlValue> getInputDb() const noexcept;
    [[nodiscard]] Result<ControlValue> getDryDb() const noexcept;
    [[nodiscard]] Result<ControlValue> getWetDb() const noexcept;
    [[nodiscard]] Result<bool> getRecordChainEnabled() const noexcept;

    Status setMainInputGain(VoiceHandle destinationVoice, ControlValue leftGain, ControlValue rightGain) noexcept;
    [[nodiscard]] Result<RoutingMatrix::StereoGain> getMainInputGain(VoiceHandle destinationVoice) const noexcept;
    Status setLoopInputGain(VoiceHandle sourceVoice,
                            VoiceHandle destinationVoice,
                            ControlValue leftGain,
                            ControlValue rightGain) noexcept;
    [[nodiscard]] Result<RoutingMatrix::StereoGain> getLoopInputGain(VoiceHandle sourceVoice,
                                                                      VoiceHandle destinationVoice) const noexcept;
    Status setLoopRouteGain(VoiceHandle destinationVoice,
                            VoiceHandle sourceVoice,
                            ControlValue leftGain,
                            ControlValue rightGain) noexcept;
    [[nodiscard]] Result<RoutingMatrix::StereoGain> getLoopRouteGain(VoiceHandle destinationVoice,
                                                                      VoiceHandle sourceVoice) const noexcept;
    Status clearInputRouting() noexcept;
    Status clearInputRouting(VoiceHandle destinationVoice) noexcept;

    Status scheduleMainInputGainChange(VoiceHandle destinationVoice,
                                       std::uint64_t targetSampleTime,
                                       ControlValue leftGain,
                                       ControlValue rightGain) noexcept;

    Status scheduleLoopRouteGainChange(VoiceHandle destinationVoice,
                                       VoiceHandle sourceVoice,
                                       std::uint64_t targetSampleTime,
                                       ControlValue leftGain,
                                       ControlValue rightGain) noexcept;

    Status scheduleSetPlaybackEnabled(VoiceHandle handle, bool enabled, std::uint64_t targetSampleTime) noexcept;
    Status scheduleSetRecordEnabled(VoiceHandle handle, bool enabled, std::uint64_t targetSampleTime) noexcept;
    Status scheduleCutToPositionAndRate(VoiceHandle handle,
                                        std::uint64_t targetSampleTime,
                                        Seconds targetPositionSeconds,
                                        double newHeadPlaybackRate) noexcept;
    Status setLoopLength(VoiceHandle handle, Seconds loopLengthSeconds) noexcept;
    Status setLoopStartKeepingLength(VoiceHandle handle, Seconds loopStartSeconds) noexcept;
    Status initLoop(VoiceHandle handle, Seconds loopStartSeconds, Seconds loopLengthSeconds) noexcept;
    Status setLoopBoundaries(VoiceHandle handle, Seconds startSeconds, Seconds endSeconds) noexcept;
    Status setLoopBoundariesFromNormalizedRecordedStartStop(LoopHandle handle, Seconds start, Seconds stop) noexcept;
    Status loadLoopAudio(LoopHandle handle, const LoopAudioData& data) noexcept;
    Status loadLoopDump(LoopHandle handle, const LoopDumpData& dump) noexcept;
    Status scheduleSetLoopBoundaries(VoiceHandle handle,
                                     std::uint64_t targetSampleTime,
                                     Seconds startSeconds,
                                     Seconds endSeconds) noexcept;
    [[nodiscard]] Result<LoopBoundaries> getLoopBoundaries(VoiceHandle handle) const noexcept;
    [[nodiscard]] Result<NormalizedRecordedLoopBoundaries> getLoopBoundariesNormalizedToRecordedSpan(
        VoiceHandle handle) const noexcept;

    Status scheduleExtendLoop(VoiceHandle handle,
                              std::uint64_t targetSampleTime,
                              std::uint32_t additionalFrames,
                              LoopEditing::InsufficientSourcePolicy insufficientSourcePolicy) noexcept;

    Status scheduleCopyLoop(VoiceHandle sourceHandle,
                            VoiceHandle destinationHandle,
                            std::uint64_t targetSampleTime) noexcept;
    Status exportLoopSnapshot(VoiceHandle handle,
                              const std::string& wavPath,
                              const std::string& jsonPath) const noexcept;

    [[nodiscard]] Result<LoopEditing::CompletedOperation> processNextPendingLoopEditingJob() noexcept;
    [[nodiscard]] Result<std::size_t> pendingLoopEditingJobCount() const noexcept;

    Status cutToPositionSeconds(VoiceHandle handle, Seconds targetPositionSeconds) noexcept;
    Status cutToNormalizedPosition(VoiceHandle handle, Seconds normalizedPosition) noexcept;
    Status cutToNormalizedRecordedPosition(LoopHandle handle, Seconds normalizedPosition) noexcept;
    [[nodiscard]] Result<Seconds> getPosition(VoiceHandle handle) const noexcept;
    [[nodiscard]] Result<Seconds> getActivePosition(VoiceHandle handle) const noexcept;
    [[nodiscard]] Result<Seconds> getSavedPosition(VoiceHandle handle) const noexcept;
    [[nodiscard]] Result<Seconds> getLoopLength(VoiceHandle handle) const noexcept;
    Status setPhaseQuantizationInterval(VoiceHandle handle, Seconds seconds) noexcept;
    Status setPhaseOffsetSeconds(VoiceHandle handle, Seconds offsetSeconds) noexcept;
    [[nodiscard]] Result<Seconds> getQuantizedPhase(VoiceHandle handle) const noexcept;

    [[nodiscard]] Result<std::size_t> popEvents(EventRecord* destination, std::size_t maxEvents) noexcept;

    Status processBlock(const DeinterleavedProcessContext& context) noexcept;
    Status processBlockInterleaved(const InterleavedProcessContext& context) noexcept;

private:
    static void executeScheduledCommand(const ScheduledCommand& command,
                                        std::uint32_t sampleOffsetInBlock,
                                        void* userData) noexcept;

    void dispatchScheduledCommand(const ScheduledCommand& command, std::uint32_t sampleOffsetInBlock) noexcept;
    void setCommandDispatchStatus(Status status) noexcept;

    [[nodiscard]] Status requireInitialized() const noexcept;
    [[nodiscard]] Status resolveVoiceId(VoiceHandle handle, VoiceId& voiceId) const noexcept;
    [[nodiscard]] Status enqueueScheduledCommand(const ScheduledCommand& command) noexcept;
    [[nodiscard]] bool isValidVoiceId(VoiceId voiceId) const noexcept;
    [[nodiscard]] static Status writeStereoPcmWav(const std::string& wavPath,
                                                  const std::vector<AudioSample>& left,
                                                  const std::vector<AudioSample>& right,
                                                  Seconds sampleRate) noexcept;
    [[nodiscard]] static Status writeLoopExportMetadataJson(
        const std::string& jsonPath,
        const LoopEditing::ExportSnapshot& snapshot,
        Seconds sampleRate,
        Seconds sourceSampleRate) noexcept;
    [[nodiscard]] static double clampGlobalDb(double db) noexcept;
    [[nodiscard]] static double dbToAmplitude(double db) noexcept;
    [[nodiscard]] Status setSendBusInternal(VoiceHandle handle, double value, std::uint32_t busIndex) noexcept;
    [[nodiscard]] Result<ControlValue> getSendBusInternal(VoiceHandle handle, std::uint32_t busIndex) const noexcept;
    [[nodiscard]] Status setGlobalDbInternal(double value, double& targetDb, LinearSmoother& smoother) noexcept;
    [[nodiscard]] Status setGlobalLagTimeInternal(Seconds lagTimeSeconds, LinearSmoother& smoother) noexcept;
    [[nodiscard]] Result<ControlValue> getGlobalDbInternal(double value) const noexcept;

    bool initialized_ = false;
    Seconds sampleRate_ = 48000.0;
    std::uint32_t maxVoices_ = 0;
    std::uint32_t maxBlockFrames_ = 0;
    std::uint64_t blockStartSampleTime_ = 0;

    Scheduler scheduler_ {};
    FxBus fxBus_ {};

    std::unique_ptr<VoiceRegistry> voiceRegistry_ {};
    std::unique_ptr<RoutingMatrix> routingMatrix_ {};
    std::unique_ptr<LoopEditing> loopEditing_ {};

    std::vector<Voice> voices_ {};
    std::vector<bool> activeVoices_ {};

    std::vector<AudioSample> sourceOutputLeft_ {};
    std::vector<AudioSample> sourceOutputRight_ {};
    std::vector<AudioSample> recordMixLeft_ {};
    std::vector<AudioSample> recordMixRight_ {};

    std::vector<const AudioSample*> sourceOutputLeftByVoice_ {};
    std::vector<const AudioSample*> sourceOutputRightByVoice_ {};
    std::vector<AudioSample*> recordMixLeftByVoice_ {};
    std::vector<AudioSample*> recordMixRightByVoice_ {};
    std::vector<std::uint32_t> activeVoiceIndicesScratch_ {};

    std::vector<AudioSample> interleavedInputLeft_ {};
    std::vector<AudioSample> interleavedInputRight_ {};
    std::vector<AudioSample> interleavedOutputLeft_ {};
    std::vector<AudioSample> interleavedOutputRight_ {};
    std::vector<AudioSample> inputToLoopsLeft_ {};
    std::vector<AudioSample> inputToLoopsRight_ {};
    std::vector<AudioSample> dryGainByFrame_ {};
    std::vector<AudioSample> wetGainByFrame_ {};
    std::vector<Seconds> phaseQuantizationIntervalSecondsByVoice_ {};
    std::vector<Seconds> phaseQuantizationOffsetSecondsByVoice_ {};

    double inputDb_ = 0.0;
    double dryDb_ = -std::numeric_limits<double>::infinity();
    double wetDb_ = 0.0;
    std::atomic<bool> recordChainEnabled_ {false};
    LinearSmoother inputAmplitudeSmoother_ {};
    LinearSmoother dryAmplitudeSmoother_ {};
    LinearSmoother wetAmplitudeSmoother_ {};

    Status commandDispatchStatus_ {StatusCode::Ok};
};

}  // namespace oooo
