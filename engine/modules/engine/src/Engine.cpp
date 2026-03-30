#include "oooo/Engine.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>

#include <json.hpp>

#include "oooo/ParameterRanges.h"
#include "oooo/RecordingStateMachine.h"

namespace oooo {

namespace {

constexpr double kGlobalDbMax = 24.0;

template <typename T>
void writeLittleEndian(std::ofstream& output, T value) {
    output.write(reinterpret_cast<const char*>(&value), sizeof(T));
}

Voice::NoteHeadStartMode toVoiceStartMode(Engine::NoteHeadStartMode mode) noexcept {
    switch (mode) {
        case Engine::NoteHeadStartMode::LoopStart:
            return Voice::NoteHeadStartMode::LoopStart;
        case Engine::NoteHeadStartMode::LastNoteHead:
            return Voice::NoteHeadStartMode::LastNoteHead;
    }
    return Voice::NoteHeadStartMode::LoopStart;
}

Voice::NotePlaybackParams toVoiceNotePlaybackParams(const Engine::NotePlaybackParams& params) noexcept {
    Voice::NotePlaybackParams converted {};
    converted.adsr.attackSeconds = params.adsr.attackSeconds;
    converted.adsr.decaySeconds = params.adsr.decaySeconds;
    converted.adsr.sustainLevel = params.adsr.sustainLevel;
    converted.adsr.releaseSeconds = params.adsr.releaseSeconds;
    converted.startMode = toVoiceStartMode(params.startMode);
    converted.noteStartPercent = params.noteStartPercent;
    converted.resetEverySeconds = params.resetEverySeconds;
    converted.resetToPercent = params.resetToPercent;
    return converted;
}

Voice::TapeStopMode toVoiceTapeStopMode(Engine::TapeStopMode mode) noexcept {
    switch (mode) {
        case Engine::TapeStopMode::Off:
            return Voice::TapeStopMode::Off;
        case Engine::TapeStopMode::Start:
            return Voice::TapeStopMode::Start;
        case Engine::TapeStopMode::Stop:
            return Voice::TapeStopMode::Stop;
        case Engine::TapeStopMode::StartStop:
            return Voice::TapeStopMode::StartStop;
    }
    return Voice::TapeStopMode::Off;
}

Engine::PlayheadKind toEnginePlayheadKind(Voice::PlayheadKind kind) noexcept {
    switch (kind) {
        case Voice::PlayheadKind::TransportActive:
            return Engine::PlayheadKind::TransportActive;
        case Voice::PlayheadKind::TransportInactive:
            return Engine::PlayheadKind::TransportInactive;
        case Voice::PlayheadKind::Note:
            return Engine::PlayheadKind::Note;
    }
    return Engine::PlayheadKind::TransportActive;
}

struct LoopDumpFrameMapping {
    std::uint32_t loopStartFrame = 0;
    std::uint32_t loopEndFrame = 0;
    std::uint32_t recordedStartFrame = 0;
    std::uint32_t recordedEndFrame = 0;
};

Status resolveLoopDumpFrameMapping(const Engine::LoopDumpMetadata& metadata,
                                   std::uint32_t dumpFrames,
                                   LoopDumpFrameMapping& mapping) noexcept {
    // Backward-compatible load policy:
    // - Legacy dumps: WAV contains only [recordedStart, recordedEnd), so loop
    //   frames must be rebased by recordedStart.
    // - Full-allocation dumps: WAV contains the entire allocation from frame 0,
    //   so metadata frames are already absolute in dumped audio.
    const bool metadataFitsDumpFrames = metadata.loopEndFrame <= dumpFrames
                                        && metadata.recordedEndFrame <= dumpFrames;
    if (metadataFitsDumpFrames) {
        mapping.loopStartFrame = metadata.loopStartFrame;
        mapping.loopEndFrame = metadata.loopEndFrame;
        mapping.recordedStartFrame = metadata.recordedStartFrame;
        mapping.recordedEndFrame = metadata.recordedEndFrame;
    } else {
        const std::uint64_t recordedSpan = static_cast<std::uint64_t>(metadata.recordedEndFrame)
                                           - static_cast<std::uint64_t>(metadata.recordedStartFrame);
        if (recordedSpan != static_cast<std::uint64_t>(dumpFrames)) {
            return Status {StatusCode::InvalidArgument};
        }
        mapping.loopStartFrame = metadata.loopStartFrame - metadata.recordedStartFrame;
        mapping.loopEndFrame = metadata.loopEndFrame - metadata.recordedStartFrame;
        mapping.recordedStartFrame = 0u;
        mapping.recordedEndFrame = dumpFrames;
    }

    if (mapping.loopEndFrame <= mapping.loopStartFrame || mapping.loopEndFrame > dumpFrames
        || mapping.recordedEndFrame <= mapping.recordedStartFrame
        || mapping.recordedEndFrame > dumpFrames) {
        return Status {StatusCode::InvalidArgument};
    }

    return Status::okStatus();
}

}  // namespace

Status Engine::initialize(const Configuration& config) noexcept {
    if (!(config.sampleRate > 0.0) || config.maxVoices == 0 || config.maxBlockFrames == 0) {
        return Status {StatusCode::InvalidArgument};
    }

    sampleRate_ = config.sampleRate;
    maxVoices_ = config.maxVoices;
    maxBlockFrames_ = config.maxBlockFrames;
    blockStartSampleTime_ = 0;

    voiceRegistry_ = std::make_unique<VoiceRegistry>(maxVoices_);
    routingMatrix_ = std::make_unique<RoutingMatrix>(maxVoices_);
    loopEditing_ = std::make_unique<LoopEditing>(maxVoices_, &scheduler_);

    voices_.clear();
    voices_.resize(maxVoices_);
    activeVoices_.assign(maxVoices_, false);

    const std::size_t voiceCapacity = static_cast<std::size_t>(maxVoices_) * static_cast<std::size_t>(maxBlockFrames_);
    sourceOutputLeft_.assign(voiceCapacity, 0.0);
    sourceOutputRight_.assign(voiceCapacity, 0.0);
    recordMixLeft_.assign(voiceCapacity, 0.0);
    recordMixRight_.assign(voiceCapacity, 0.0);

    sourceOutputLeftByVoice_.assign(maxVoices_, nullptr);
    sourceOutputRightByVoice_.assign(maxVoices_, nullptr);
    recordMixLeftByVoice_.assign(maxVoices_, nullptr);
    recordMixRightByVoice_.assign(maxVoices_, nullptr);
    activeVoiceIndicesScratch_.clear();
    activeVoiceIndicesScratch_.reserve(maxVoices_);

    interleavedInputLeft_.assign(maxBlockFrames_, 0.0);
    interleavedInputRight_.assign(maxBlockFrames_, 0.0);
    interleavedOutputLeft_.assign(maxBlockFrames_, 0.0);
    interleavedOutputRight_.assign(maxBlockFrames_, 0.0);
    inputToLoopsLeft_.assign(maxBlockFrames_, 0.0);
    inputToLoopsRight_.assign(maxBlockFrames_, 0.0);
    dryGainByFrame_.assign(maxBlockFrames_, 0.0);
    wetGainByFrame_.assign(maxBlockFrames_, 1.0);
    phaseQuantizationIntervalSecondsByVoice_.assign(maxVoices_, 0.0);
    phaseQuantizationOffsetSecondsByVoice_.assign(maxVoices_, 0.0);

    inputDb_ = 0.0;
    dryDb_ = -std::numeric_limits<double>::infinity();
    wetDb_ = 0.0;
    inputAmplitudeSmoother_.reset(dbToAmplitude(inputDb_));
    dryAmplitudeSmoother_.reset(dbToAmplitude(dryDb_));
    wetAmplitudeSmoother_.reset(dbToAmplitude(wetDb_));

    fxBus_.prepare(sampleRate_, maxBlockFrames_, maxVoices_);
    fxBus_.reset();

    initialized_ = true;
    return Status::okStatus();
}

Result<Engine::LoopHandle> Engine::createLoop(const LoopConfiguration& config) noexcept {
    if (!(sampleRate_ > 0.0) || !(config.initialStartSeconds >= 0.0) || config.initialLengthSeconds <= 0.0) {
        return Result<LoopHandle>::failure(StatusCode::InvalidArgument);
    }

    const std::uint64_t initialStartFrames =
        static_cast<std::uint64_t>(std::llround(config.initialStartSeconds * sampleRate_));
    const std::uint64_t initialLengthFrames =
        static_cast<std::uint64_t>(std::llround(config.initialLengthSeconds * sampleRate_));
    if (initialLengthFrames == 0 || initialLengthFrames > config.bufferFrames
        || initialLengthFrames > std::numeric_limits<std::uint32_t>::max()) {
        return Result<LoopHandle>::failure(StatusCode::InvalidArgument);
    }
    if (initialStartFrames > std::numeric_limits<std::uint32_t>::max()) {
        return Result<LoopHandle>::failure(StatusCode::InvalidArgument);
    }
    const std::uint64_t initialEndFrames = initialStartFrames + initialLengthFrames;
    if (initialEndFrames > config.bufferFrames || initialEndFrames > std::numeric_limits<std::uint32_t>::max()) {
        return Result<LoopHandle>::failure(StatusCode::InvalidArgument);
    }

    const auto createResult = createVoice(VoiceConfiguration {
        config.bufferLeft,
        config.bufferRight,
        config.bufferFrames,
        static_cast<std::uint32_t>(initialStartFrames),
        static_cast<std::uint32_t>(initialEndFrames),
        config.crossfadeTimeSeconds});
    if (!createResult.ok()) {
        return Result<LoopHandle>::failure(createResult.status().code);
    }

    const LoopHandle handle = createResult.value();
    auto failAndDestroy = [&](StatusCode code) {
        (void)destroyVoice(handle);
        return Result<LoopHandle>::failure(code);
    };

    if (const auto status = setMainInputGain(handle, config.mainInputLeftGain, config.mainInputRightGain); !status.ok()) {
        return failAndDestroy(status.code);
    }
    if (const auto status = setInputWriteGain(handle, config.inputWriteGain); !status.ok()) {
        return failAndDestroy(status.code);
    }
    if (const auto status = setBufferKeepGain(handle, config.bufferKeepGain); !status.ok()) {
        return failAndDestroy(status.code);
    }
    voices_[handle.voiceId.value].setNotePlaybackParams(toVoiceNotePlaybackParams(config.notePlaybackParams));
    voices_[handle.voiceId.value].setTapeStopMode(toVoiceTapeStopMode(config.tapeStopMode));
    if (const auto status = initLoop(handle, config.initialStartSeconds, config.initialLengthSeconds); !status.ok()) {
        return failAndDestroy(status.code);
    }

    return Result<LoopHandle>::success(handle);
}

Status Engine::destroyLoop(LoopHandle handle) noexcept {
    return destroyVoice(handle);
}

Status Engine::clearLoopAudio(LoopHandle handle) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    return voices_[voiceId.value].clearAudioData();
}

Status Engine::updateLoop(LoopHandle handle, const LoopParamsDelta& delta) noexcept {
    if (delta.mainInputLeftGain.has_value() || delta.mainInputRightGain.has_value()) {
        const auto currentGain = getMainInputGain(handle);
        if (!currentGain.ok()) {
            return Status {currentGain.status().code};
        }
        const auto gain = currentGain.value();
        const ControlValue left = delta.mainInputLeftGain.value_or(gain.left);
        const ControlValue right = delta.mainInputRightGain.value_or(gain.right);
        const auto status = setMainInputGain(handle, left, right);
        if (!status.ok()) {
            return status;
        }
    }

    if (delta.inputWriteGain.has_value()) {
        const auto status = setInputWriteGain(handle, delta.inputWriteGain.value());
        if (!status.ok()) {
            return status;
        }
    }
    if (delta.bufferKeepGain.has_value()) {
        const auto status = setBufferKeepGain(handle, delta.bufferKeepGain.value());
        if (!status.ok()) {
            return status;
        }
    }
    if (delta.pan.has_value()) {
        const auto status = setPan(handle, delta.pan->position, delta.pan->lagTimeSeconds);
        if (!status.ok()) {
            return status;
        }
    }
    if (delta.volume.has_value()) {
        const auto status = setVolume(handle, delta.volume->db, delta.volume->lagTimeSeconds);
        if (!status.ok()) {
            return status;
        }
    }
    if (delta.notePlaybackParams.has_value()) {
        VoiceId voiceId {};
        const Status status = resolveVoiceId(handle, voiceId);
        if (!status.ok()) {
            return status;
        }
        voices_[voiceId.value].setNotePlaybackParams(toVoiceNotePlaybackParams(*delta.notePlaybackParams));
    }
    if (delta.tapeStopMode.has_value()) {
        VoiceId voiceId {};
        const Status status = resolveVoiceId(handle, voiceId);
        if (!status.ok()) {
            return status;
        }
        voices_[voiceId.value].setTapeStopMode(toVoiceTapeStopMode(*delta.tapeStopMode));
    }

    return Status::okStatus();
}

Status Engine::commandLoop(LoopHandle handle, LoopCommand command) noexcept {
    switch (command) {
        case LoopCommand::TogglePlayback:
            return pressPlay(handle);
        case LoopCommand::ToggleRecording:
            return pressRecord(handle);
        case LoopCommand::StartPlayback:
            return setPlaybackEnabled(handle, true);
        case LoopCommand::StopPlayback:
            return setPlaybackEnabled(handle, false);
        case LoopCommand::StartRecording: {
            const auto playbackStatus = setPlaybackEnabled(handle, true);
            if (!playbackStatus.ok()) {
                return playbackStatus;
            }
            return setRecordEnabled(handle, true);
        }
        case LoopCommand::StopRecording:
            return setRecordEnabled(handle, false);
    }

    return Status {StatusCode::InvalidArgument};
}

Result<Engine::LoopSnapshot> Engine::getLoopSnapshot(LoopHandle handle) const noexcept {
    LoopSnapshot snapshot {};
    VoiceId voiceId {};
    const Status voiceStatus = resolveVoiceId(handle, voiceId);
    if (!voiceStatus.ok()) {
        return Result<LoopSnapshot>::failure(voiceStatus.code);
    }

    const auto position = getPosition(handle);
    if (!position.ok()) {
        return Result<LoopSnapshot>::failure(position.status().code);
    }
    snapshot.positionSeconds = position.value();

    const auto loopLength = getLoopLength(handle);
    if (!loopLength.ok()) {
        return Result<LoopSnapshot>::failure(loopLength.status().code);
    }
    snapshot.loopLengthSeconds = loopLength.value();
    snapshot.allocationLengthSeconds =
        static_cast<Seconds>(voices_[voiceId.value].bufferFrames()) / sampleRate_;

    const auto boundaries = getLoopBoundaries(handle);
    if (!boundaries.ok()) {
        return Result<LoopSnapshot>::failure(boundaries.status().code);
    }
    const Voice& voice = voices_[voiceId.value];

    const double start = boundaries.value().startSeconds;
    const double length = boundaries.value().endSeconds - boundaries.value().startSeconds;
    if (length > 0.0) {
        double normalized = (snapshot.positionSeconds - start) / length;
        normalized -= std::floor(normalized);
        if (normalized < 0.0) {
            normalized += 1.0;
        }
        snapshot.normalizedHeadPosition = normalized;
    } else {
        snapshot.normalizedHeadPosition = 0.0;
    }

    double recordedReferenceStartSeconds = start;
    double recordedReferenceEndSeconds = boundaries.value().endSeconds;
    if (voice.hasRecordedReferenceSpan()) {
        const std::uint32_t recordedStartFrame = voice.recordedReferenceStartFrame();
        const std::uint32_t recordedEndFrame = voice.recordedReferenceEndFrame();
        if (recordedEndFrame > recordedStartFrame) {
            recordedReferenceStartSeconds = static_cast<Seconds>(recordedStartFrame) / sampleRate_;
            recordedReferenceEndSeconds = static_cast<Seconds>(recordedEndFrame) / sampleRate_;
        }
    }
    snapshot.recordedReferenceStartSeconds = recordedReferenceStartSeconds;
    snapshot.recordedReferenceEndSeconds = recordedReferenceEndSeconds;
    const double recordedReferenceLength = recordedReferenceEndSeconds - recordedReferenceStartSeconds;
    if (recordedReferenceLength > 0.0) {
        snapshot.normalizedRecordedHeadPosition =
            (snapshot.positionSeconds - recordedReferenceStartSeconds) / recordedReferenceLength;
    } else {
        snapshot.normalizedRecordedHeadPosition = 0.0;
    }

    const auto playback = getPlaybackMode(handle);
    if (!playback.ok()) {
        return Result<LoopSnapshot>::failure(playback.status().code);
    }
    snapshot.isPlaying = playback.value();

    const auto recording = getRecordingMode(handle);
    if (!recording.ok()) {
        return Result<LoopSnapshot>::failure(recording.status().code);
    }
    snapshot.isRecording = recording.value();
    snapshot.basePlaybackRate = voice.basePlaybackRate();
    snapshot.playbackRate = voice.activeHeadPlaybackRate();
    snapshot.postPanCurrent = voice.postPanCurrent();
    snapshot.postPanTarget = voice.postPanTarget();
    auto linearToDb = [](double linear) {
        if (!(linear > 0.0)) {
            return -160.0;
        }
        return 20.0 * std::log10(linear);
    };
    snapshot.postVolumeCurrentDb = linearToDb(voice.postOutputGainCurrent());
    snapshot.postVolumeTargetDb = linearToDb(voice.postOutputGainTarget());

    return Result<LoopSnapshot>::success(snapshot);
}

Status Engine::noteOn(LoopHandle handle, std::uint8_t midiNote, std::uint8_t velocity) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    return voices_[voiceId.value].noteOn(midiNote, velocity);
}

Status Engine::noteOff(LoopHandle handle, std::uint8_t midiNote) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    return voices_[voiceId.value].noteOff(midiNote);
}

Result<std::vector<Engine::PlayheadSnapshot>> Engine::getLoopPlayheads(LoopHandle handle) const noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return Result<std::vector<PlayheadSnapshot>>::failure(status.code);
    }

    const auto voiceSnapshots = voices_[voiceId.value].getPlayheadSnapshots();
    std::vector<PlayheadSnapshot> snapshots {};
    snapshots.reserve(voiceSnapshots.size());
    for (const auto& snapshot : voiceSnapshots) {
        PlayheadSnapshot converted {};
        converted.kind = toEnginePlayheadKind(snapshot.kind);
        converted.state = snapshot.state;
        converted.positionSeconds = snapshot.positionSeconds;
        converted.normalizedPosition = snapshot.normalizedPosition;
        converted.playbackRate = snapshot.playbackRate;
        converted.envelopeLevel = snapshot.envelopeLevel;
        converted.midiNote = snapshot.midiNote;
        converted.releasing = snapshot.releasing;
        snapshots.push_back(converted);
    }
    return Result<std::vector<PlayheadSnapshot>>::success(snapshots);
}

Result<std::uint64_t> Engine::getLoopWrapCount(LoopHandle handle) const noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return Result<std::uint64_t>::failure(status.code);
    }
    return Result<std::uint64_t>::success(voices_[voiceId.value].wrapCount());
}

Result<VoiceHandle> Engine::createVoice(const VoiceConfiguration& config) noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return Result<VoiceHandle>::failure(initStatus.code);
    }

    const Result<VoiceHandle> createResult = voiceRegistry_->createVoice();
    if (!createResult.ok()) {
        return Result<VoiceHandle>::failure(createResult.status().code);
    }

    const VoiceHandle handle = createResult.value();
    const VoiceId voiceId = handle.voiceId;

    Voice::Configuration voiceConfig {};
    voiceConfig.sampleRate = sampleRate_;
    voiceConfig.bufferLeft = config.bufferLeft;
    voiceConfig.bufferRight = config.bufferRight;
    voiceConfig.bufferFrames = config.bufferFrames;
    voiceConfig.loopStartFrame = config.loopStartFrame;
    voiceConfig.loopEndFrame = config.loopEndFrame;
    voiceConfig.crossfadeTimeSeconds = config.crossfadeTimeSeconds;
    voiceConfig.voiceId = voiceId;

    Voice& voice = voices_[voiceId.value];
    const Status initVoiceStatus = voice.initialize(voiceConfig);
    if (!initVoiceStatus.ok()) {
        (void)voiceRegistry_->destroyVoice(handle);
        return Result<VoiceHandle>::failure(initVoiceStatus.code);
    }

    voice.setScheduler(&scheduler_);
    voice.setTimelineStartSample(blockStartSampleTime_);

    Status status = loopEditing_->setVoiceStorage(voiceId, config.bufferLeft, config.bufferRight, config.bufferFrames);
    if (!status.ok()) {
        (void)voiceRegistry_->destroyVoice(handle);
        return Result<VoiceHandle>::failure(status.code);
    }

    status = loopEditing_->setLoopRegion(voiceId, config.loopStartFrame, config.loopEndFrame);
    if (!status.ok()) {
        (void)voiceRegistry_->destroyVoice(handle);
        return Result<VoiceHandle>::failure(status.code);
    }

    status = loopEditing_->setRecordedBounds(voiceId, config.loopStartFrame, config.loopEndFrame);
    if (!status.ok()) {
        (void)voiceRegistry_->destroyVoice(handle);
        return Result<VoiceHandle>::failure(status.code);
    }

    activeVoices_[voiceId.value] = true;
    return Result<VoiceHandle>::success(handle);
}

Status Engine::destroyVoice(VoiceHandle handle) noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return initStatus;
    }

    VoiceId voiceId {};
    const Status resolveStatus = resolveVoiceId(handle, voiceId);
    if (!resolveStatus.ok()) {
        return resolveStatus;
    }

    const Status destroyStatus = voiceRegistry_->destroyVoice(handle);
    if (!destroyStatus.ok()) {
        return destroyStatus;
    }

    activeVoices_[voiceId.value] = false;
    voices_[voiceId.value] = Voice {};

    (void)fxBus_.setSendBus1(voiceId, 0.0);
    (void)fxBus_.setSendBus2(voiceId, 0.0);
    (void)fxBus_.setSendBus3(voiceId, 0.0);
    phaseQuantizationIntervalSecondsByVoice_[voiceId.value] = 0.0;
    phaseQuantizationOffsetSecondsByVoice_[voiceId.value] = 0.0;

    (void)routingMatrix_->setMainInputGain(voiceId, 0.0, 0.0);
    for (std::uint32_t source = 0; source < maxVoices_; ++source) {
        if (source == voiceId.value) {
            continue;
        }
        (void)routingMatrix_->setLoopRouteGain(voiceId, VoiceId {source}, 0.0, 0.0);
        (void)routingMatrix_->setLoopRouteGain(VoiceId {source}, voiceId, 0.0, 0.0);
    }

    return Status::okStatus();
}

Result<std::uint32_t> Engine::activeVoiceCount() const noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return Result<std::uint32_t>::failure(initStatus.code);
    }
    return Result<std::uint32_t>::success(voiceRegistry_->activeVoiceCount());
}

Status Engine::setPlaybackEnabled(VoiceHandle handle, bool enabled) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].setPlaybackEnabled(enabled);
    if (!enabled) {
        (void)voiceRegistry_->setSavedPosition(handle,
                                               voices_[voiceId.value].displayHeadPositionSeconds(),
                                               blockStartSampleTime_);
    }
    return Status::okStatus();
}

Status Engine::setRecordEnabled(VoiceHandle handle, bool enabled) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].setRecordEnabled(enabled);
    return Status::okStatus();
}

Result<bool> Engine::getPlaybackEnabled(VoiceHandle handle) const noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return Result<bool>::failure(status.code);
    }
    return Result<bool>::success(voices_[voiceId.value].isPlaybackEnabled());
}

Result<bool> Engine::getRecordEnabled(VoiceHandle handle) const noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return Result<bool>::failure(status.code);
    }
    return Result<bool>::success(voices_[voiceId.value].isRecordEnabled());
}

Result<bool> Engine::getPlaybackMode(VoiceHandle handle) const noexcept {
    const auto enabled = getPlaybackEnabled(handle);
    if (!enabled.ok()) {
        return Result<bool>::failure(enabled.status().code);
    }
    return Result<bool>::success(enabled.value());
}

Result<bool> Engine::getRecordingMode(VoiceHandle handle) const noexcept {
    const auto enabled = getRecordEnabled(handle);
    if (!enabled.ok()) {
        return Result<bool>::failure(enabled.status().code);
    }
    return Result<bool>::success(enabled.value());
}

Status Engine::pressPlay(VoiceHandle handle) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }

    Voice& voice = voices_[voiceId.value];
    const bool isPlaying = voice.isPlaybackEnabled();
    const bool isRecording = voice.isRecordEnabled();

    if (!isPlaying) {
        voice.setPlaybackEnabled(true);
    } else if (!isRecording) {
        voice.setPlaybackEnabled(false);
    } else {
        voice.setRecordEnabled(false);
    }

    return Status::okStatus();
}

Status Engine::pressRecord(VoiceHandle handle) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }

    Voice& voice = voices_[voiceId.value];
    const bool isPlaying = voice.isPlaybackEnabled();
    const bool isRecording = voice.isRecordEnabled();

    if (!isRecording && !isPlaying) {
        voice.setPlaybackEnabled(true);
        voice.setRecordEnabled(true);
    } else if (!isRecording && isPlaying) {
        voice.setRecordEnabled(true);
    } else {
        voice.setRecordEnabled(false);
        voice.setPlaybackEnabled(true);
    }

    return Status::okStatus();
}

Status Engine::setRecordMode(VoiceHandle handle, RecordMode mode) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].setRecordMode(mode);
    return Status::okStatus();
}

Status Engine::setRecordOnceSpanFrames(VoiceHandle handle, std::uint64_t frames) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }

    return voices_[voiceId.value].setRecordOnceSpanFrames(frames);
}

Status Engine::setLoopEnabled(VoiceHandle handle, bool enabled) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].setLoopEnabled(enabled);
    return Status::okStatus();
}

Status Engine::setPlaybackRate(VoiceHandle handle, double playbackRate) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].setPlaybackRate(playbackRate);
    return Status::okStatus();
}

Status Engine::setTapeBias(VoiceHandle handle, double tapeBias) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].tapeStage().setTapeBias(tapeBias);
    return Status::okStatus();
}

Status Engine::setTapePregain(VoiceHandle handle, double tapePregain) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].tapeStage().setTapePregain(tapePregain);
    return Status::okStatus();
}

Status Engine::setTapeBassFrequency(VoiceHandle handle, double tapeBassFrequencyHz) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].tapeStage().setTapeBassFrequency(tapeBassFrequencyHz);
    return Status::okStatus();
}

Status Engine::setTapeBassBoost(VoiceHandle handle, double tapeBassBoostDb) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].tapeStage().setTapeBassBoost(tapeBassBoostDb);
    return Status::okStatus();
}

Status Engine::setTapeBassQ(VoiceHandle handle, double tapeBassQ) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].tapeStage().setTapeBassQ(tapeBassQ);
    return Status::okStatus();
}

Result<double> Engine::getTapeBias(VoiceHandle handle) const noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return Result<double>::failure(status.code);
    }
    return Result<double>::success(voices_[voiceId.value].tapeStage().getTapeBias());
}

Result<double> Engine::getTapePregain(VoiceHandle handle) const noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return Result<double>::failure(status.code);
    }
    return Result<double>::success(voices_[voiceId.value].tapeStage().getTapePregain());
}

Result<double> Engine::getTapeBassFrequency(VoiceHandle handle) const noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return Result<double>::failure(status.code);
    }
    return Result<double>::success(voices_[voiceId.value].tapeStage().getTapeBassFrequency());
}

Result<double> Engine::getTapeBassBoost(VoiceHandle handle) const noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return Result<double>::failure(status.code);
    }
    return Result<double>::success(voices_[voiceId.value].tapeStage().getTapeBassBoost());
}

Result<double> Engine::getTapeBassQ(VoiceHandle handle) const noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return Result<double>::failure(status.code);
    }
    return Result<double>::success(voices_[voiceId.value].tapeStage().getTapeBassQ());
}

Status Engine::setBufferKeepGain(VoiceHandle handle, double bufferKeepGain) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].setBufferKeepGain(bufferKeepGain);
    return Status::okStatus();
}

Status Engine::setInputWriteGain(VoiceHandle handle, double inputWriteGain) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].setInputWriteGain(inputWriteGain);
    return Status::okStatus();
}

Status Engine::setPlaybackRateSlewTime(VoiceHandle handle, Seconds slewTimeSeconds) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].setPlaybackRateSlewTime(slewTimeSeconds);
    return Status::okStatus();
}

Status Engine::setBufferKeepGainSlewTime(VoiceHandle handle, Seconds slewTimeSeconds) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].setBufferKeepGainSlewTime(slewTimeSeconds);
    return Status::okStatus();
}

Status Engine::setInputWriteGainSlewTime(VoiceHandle handle, Seconds slewTimeSeconds) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].setInputWriteGainSlewTime(slewTimeSeconds);
    return Status::okStatus();
}

Status Engine::setCrossfadeTimeSeconds(VoiceHandle handle, Seconds crossfadeTimeSeconds) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].setCrossfadeTimeSeconds(crossfadeTimeSeconds);
    return Status::okStatus();
}

Status Engine::setPostRollDurationSeconds(VoiceHandle handle, Seconds postRollDurationSeconds) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].setPostRollDurationSeconds(postRollDurationSeconds);
    return Status::okStatus();
}

Status Engine::setPostOutputGainSlewTime(VoiceHandle handle, Seconds slewTimeSeconds) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].setPostOutputGainSlewTime(slewTimeSeconds);
    return Status::okStatus();
}

Status Engine::setPostPanSlewTime(VoiceHandle handle, Seconds slewTimeSeconds) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].setPostPanSlewTime(slewTimeSeconds);
    return Status::okStatus();
}

Status Engine::setFilterControlSlewTime(VoiceHandle handle, Seconds slewTimeSeconds) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].setFilterControlSlewTime(slewTimeSeconds);
    return Status::okStatus();
}

Status Engine::setSendSlewTime(VoiceHandle handle, Seconds slewTimeSeconds) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].setSendSlewTime(slewTimeSeconds);
    return fxBus_.setSendSlewTime(slewTimeSeconds);
}

Status Engine::setPostOutputGain(VoiceHandle handle, double postOutputGain) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].setPostOutputGain(postOutputGain);
    return Status::okStatus();
}

Status Engine::setPostGain(VoiceHandle handle, double postGain) noexcept {
    return setPostOutputGain(handle, postGain);
}

Status Engine::setPostPanPosition(VoiceHandle handle, double postPanPosition) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].setPostPanPosition(postPanPosition);
    return Status::okStatus();
}

Status Engine::setPostHighpassCutoffHz(VoiceHandle handle, double cutoffHz) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].setPostHpfCutoffHz(cutoffHz);
    return Status::okStatus();
}

Status Engine::setPostHighpassQ(VoiceHandle handle, double q) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].setPostHpfQ(q);
    return Status::okStatus();
}

Status Engine::setPostLowpassCutoffHz(VoiceHandle handle, double cutoffHz) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].setPostLpfCutoffHz(cutoffHz);
    return Status::okStatus();
}

Status Engine::setPostLowpassQ(VoiceHandle handle, double q) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    voices_[voiceId.value].setPostLpfQ(q);
    return Status::okStatus();
}

Result<double> Engine::getPostHighpassCutoffHz(VoiceHandle handle) const noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return Result<double>::failure(status.code);
    }
    return Result<double>::success(voices_[voiceId.value].postHpfCutoffHz());
}

Result<double> Engine::getPostHighpassQ(VoiceHandle handle) const noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return Result<double>::failure(status.code);
    }
    return Result<double>::success(voices_[voiceId.value].postHpfQ());
}

Result<double> Engine::getPostLowpassCutoffHz(VoiceHandle handle) const noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return Result<double>::failure(status.code);
    }
    return Result<double>::success(voices_[voiceId.value].postLpfCutoffHz());
}

Result<double> Engine::getPostLowpassQ(VoiceHandle handle) const noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return Result<double>::failure(status.code);
    }
    return Result<double>::success(voices_[voiceId.value].postLpfQ());
}

Status Engine::setPan(VoiceHandle handle, double panPosition, Seconds lagTimeSeconds) noexcept {
    const Status lagStatus = setPostPanSlewTime(handle, lagTimeSeconds);
    if (!lagStatus.ok()) {
        return lagStatus;
    }
    return setPostPanPosition(handle, panPosition);
}

Status Engine::setVolume(VoiceHandle handle, double volumeDb, Seconds lagTimeSeconds) noexcept {
    const Status lagStatus = setPostOutputGainSlewTime(handle, lagTimeSeconds);
    if (!lagStatus.ok()) {
        return lagStatus;
    }
    const double linear = dbToAmplitude(volumeDb);
    return setPostOutputGain(handle, linear);
}

Status Engine::setSendBus1(VoiceHandle handle, double sendBus1) noexcept {
    return setSendBusInternal(handle, sendBus1, 1);
}

Status Engine::setSendBus2(VoiceHandle handle, double sendBus2) noexcept {
    return setSendBusInternal(handle, sendBus2, 2);
}

Status Engine::setSendBus3(VoiceHandle handle, double sendBus3) noexcept {
    return setSendBusInternal(handle, sendBus3, 3);
}

Status Engine::setSendReverb(VoiceHandle handle, double sendReverb) noexcept {
    return setSendBus1(handle, sendReverb);
}

Result<ControlValue> Engine::getSendBus1(VoiceHandle handle) const noexcept {
    return getSendBusInternal(handle, 1);
}

Result<ControlValue> Engine::getSendBus2(VoiceHandle handle) const noexcept {
    return getSendBusInternal(handle, 2);
}

Result<ControlValue> Engine::getSendBus3(VoiceHandle handle) const noexcept {
    return getSendBusInternal(handle, 3);
}

Status Engine::setInputDb(double inputDb) noexcept {
    return setGlobalDbInternal(inputDb, inputDb_, inputAmplitudeSmoother_);
}

Status Engine::setDryDb(double dryDb) noexcept {
    return setGlobalDbInternal(dryDb, dryDb_, dryAmplitudeSmoother_);
}

Status Engine::setWetDb(double wetDb) noexcept {
    return setGlobalDbInternal(wetDb, wetDb_, wetAmplitudeSmoother_);
}

Status Engine::setInputDbLagTime(Seconds lagTimeSeconds) noexcept {
    return setGlobalLagTimeInternal(lagTimeSeconds, inputAmplitudeSmoother_);
}

Status Engine::setDryDbLagTime(Seconds lagTimeSeconds) noexcept {
    return setGlobalLagTimeInternal(lagTimeSeconds, dryAmplitudeSmoother_);
}

Status Engine::setWetDbLagTime(Seconds lagTimeSeconds) noexcept {
    return setGlobalLagTimeInternal(lagTimeSeconds, wetAmplitudeSmoother_);
}

Status Engine::setReverbPredelayMs(double predelayMs) noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return initStatus;
    }
    return fxBus_.setReverbPredelayMs(predelayMs);
}

Status Engine::setReverbPredelayLagTime(Seconds lagTimeSeconds) noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return initStatus;
    }
    return fxBus_.setReverbPredelayLagTime(lagTimeSeconds);
}

Status Engine::setReverbInputAmountPercent(double inputAmountPercent) noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return initStatus;
    }
    return fxBus_.setReverbInputAmountPercent(inputAmountPercent);
}

Status Engine::setReverbInputAmountLagTime(Seconds lagTimeSeconds) noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return initStatus;
    }
    return fxBus_.setReverbInputAmountLagTime(lagTimeSeconds);
}

Status Engine::setReverbInputLowpassCutoffHz(double cutoffHz) noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return initStatus;
    }
    return fxBus_.setReverbInputLowpassCutoffHz(cutoffHz);
}

Status Engine::setReverbInputLowpassLagTime(Seconds lagTimeSeconds) noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return initStatus;
    }
    return fxBus_.setReverbInputLowpassLagTime(lagTimeSeconds);
}

Status Engine::setReverbInputHighpassCutoffHz(double cutoffHz) noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return initStatus;
    }
    return fxBus_.setReverbInputHighpassCutoffHz(cutoffHz);
}

Status Engine::setReverbInputHighpassLagTime(Seconds lagTimeSeconds) noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return initStatus;
    }
    return fxBus_.setReverbInputHighpassLagTime(lagTimeSeconds);
}

Status Engine::setReverbDampingHz(double dampingHz) noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return initStatus;
    }
    return fxBus_.setReverbDampingHz(dampingHz);
}

Status Engine::setReverbDampingLagTime(Seconds lagTimeSeconds) noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return initStatus;
    }
    return fxBus_.setReverbDampingLagTime(lagTimeSeconds);
}

Status Engine::setReverbModulatorFrequencyHz(double frequencyHz) noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return initStatus;
    }
    return fxBus_.setReverbModulatorFrequencyHz(frequencyHz);
}

Status Engine::setReverbModulatorFrequencyLagTime(Seconds lagTimeSeconds) noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return initStatus;
    }
    return fxBus_.setReverbModulatorFrequencyLagTime(lagTimeSeconds);
}

Status Engine::setReverbModulatorDepthMs(double depthMs) noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return initStatus;
    }
    return fxBus_.setReverbModulatorDepthMs(depthMs);
}

Status Engine::setReverbModulatorDepthLagTime(Seconds lagTimeSeconds) noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return initStatus;
    }
    return fxBus_.setReverbModulatorDepthLagTime(lagTimeSeconds);
}

Status Engine::setRecordChainEnabled(bool enabled) noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return initStatus;
    }

    recordChainEnabled_.store(enabled, std::memory_order_relaxed);
    return Status::okStatus();
}

Result<ControlValue> Engine::getInputDb() const noexcept {
    return getGlobalDbInternal(inputDb_);
}

Result<ControlValue> Engine::getDryDb() const noexcept {
    return getGlobalDbInternal(dryDb_);
}

Result<ControlValue> Engine::getWetDb() const noexcept {
    return getGlobalDbInternal(wetDb_);
}

Result<bool> Engine::getRecordChainEnabled() const noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return Result<bool>::failure(initStatus.code);
    }

    return Result<bool>::success(recordChainEnabled_.load(std::memory_order_relaxed));
}

Status Engine::setMainInputGain(VoiceHandle destinationVoice, ControlValue leftGain, ControlValue rightGain) noexcept {
    VoiceId destinationVoiceId {};
    const Status status = resolveVoiceId(destinationVoice, destinationVoiceId);
    if (!status.ok()) {
        return status;
    }

    return routingMatrix_->setMainInputGain(destinationVoiceId, leftGain, rightGain);
}

Result<RoutingMatrix::StereoGain> Engine::getMainInputGain(VoiceHandle destinationVoice) const noexcept {
    VoiceId destinationVoiceId {};
    const Status status = resolveVoiceId(destinationVoice, destinationVoiceId);
    if (!status.ok()) {
        return Result<RoutingMatrix::StereoGain>::failure(status.code);
    }
    return routingMatrix_->getMainInputGain(destinationVoiceId);
}

Status Engine::setLoopInputGain(VoiceHandle sourceVoice,
                                VoiceHandle destinationVoice,
                                ControlValue leftGain,
                                ControlValue rightGain) noexcept {
    return setLoopRouteGain(destinationVoice, sourceVoice, leftGain, rightGain);
}

Result<RoutingMatrix::StereoGain> Engine::getLoopInputGain(VoiceHandle sourceVoice,
                                                           VoiceHandle destinationVoice) const noexcept {
    return getLoopRouteGain(destinationVoice, sourceVoice);
}

Status Engine::setLoopRouteGain(VoiceHandle destinationVoice,
                                VoiceHandle sourceVoice,
                                ControlValue leftGain,
                                ControlValue rightGain) noexcept {
    VoiceId destinationVoiceId {};
    Status status = resolveVoiceId(destinationVoice, destinationVoiceId);
    if (!status.ok()) {
        return status;
    }

    VoiceId sourceVoiceId {};
    status = resolveVoiceId(sourceVoice, sourceVoiceId);
    if (!status.ok()) {
        return status;
    }

    return routingMatrix_->setLoopRouteGain(destinationVoiceId, sourceVoiceId, leftGain, rightGain);
}

Result<RoutingMatrix::StereoGain> Engine::getLoopRouteGain(VoiceHandle destinationVoice,
                                                           VoiceHandle sourceVoice) const noexcept {
    VoiceId destinationVoiceId {};
    Status status = resolveVoiceId(destinationVoice, destinationVoiceId);
    if (!status.ok()) {
        return Result<RoutingMatrix::StereoGain>::failure(status.code);
    }

    VoiceId sourceVoiceId {};
    status = resolveVoiceId(sourceVoice, sourceVoiceId);
    if (!status.ok()) {
        return Result<RoutingMatrix::StereoGain>::failure(status.code);
    }

    return routingMatrix_->getLoopRouteGain(destinationVoiceId, sourceVoiceId);
}

Status Engine::clearInputRouting() noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return initStatus;
    }
    return routingMatrix_->clearAllGains();
}

Status Engine::clearInputRouting(VoiceHandle destinationVoice) noexcept {
    VoiceId destinationVoiceId {};
    const Status status = resolveVoiceId(destinationVoice, destinationVoiceId);
    if (!status.ok()) {
        return status;
    }

    Status clearStatus = routingMatrix_->setMainInputGain(destinationVoiceId, 0.0, 0.0);
    if (!clearStatus.ok()) {
        return clearStatus;
    }

    for (std::uint32_t source = 0; source < maxVoices_; ++source) {
        const VoiceId sourceId {source};
        if (!routingMatrix_->selfRoutingEnabled() && sourceId == destinationVoiceId) {
            continue;
        }
        clearStatus = routingMatrix_->setLoopRouteGain(destinationVoiceId, sourceId, 0.0, 0.0);
        if (!clearStatus.ok()) {
            return clearStatus;
        }
    }

    return Status::okStatus();
}

Status Engine::scheduleMainInputGainChange(VoiceHandle destinationVoice,
                                           std::uint64_t targetSampleTime,
                                           ControlValue leftGain,
                                           ControlValue rightGain) noexcept {
    VoiceId destinationVoiceId {};
    const Status status = resolveVoiceId(destinationVoice, destinationVoiceId);
    if (!status.ok()) {
        return status;
    }

    return routingMatrix_->scheduleMainInputGainChange(destinationVoiceId, targetSampleTime, leftGain, rightGain);
}

Status Engine::scheduleLoopRouteGainChange(VoiceHandle destinationVoice,
                                           VoiceHandle sourceVoice,
                                           std::uint64_t targetSampleTime,
                                           ControlValue leftGain,
                                           ControlValue rightGain) noexcept {
    VoiceId destinationVoiceId {};
    Status status = resolveVoiceId(destinationVoice, destinationVoiceId);
    if (!status.ok()) {
        return status;
    }

    VoiceId sourceVoiceId {};
    status = resolveVoiceId(sourceVoice, sourceVoiceId);
    if (!status.ok()) {
        return status;
    }

    return routingMatrix_->scheduleLoopRouteGainChange(destinationVoiceId,
                                                       sourceVoiceId,
                                                       targetSampleTime,
                                                       leftGain,
                                                       rightGain);
}

Status Engine::scheduleSetPlaybackEnabled(VoiceHandle handle, bool enabled, std::uint64_t targetSampleTime) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }

    ScheduledCommand command {};
    command.commandType = CommandType::SetPlaybackEnabled;
    command.voiceId = voiceId;
    command.targetSampleTime = targetSampleTime;
    command.commandValue = enabled ? 1.0 : 0.0;
    return enqueueScheduledCommand(command);
}

Status Engine::scheduleSetRecordEnabled(VoiceHandle handle, bool enabled, std::uint64_t targetSampleTime) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }

    ScheduledCommand command {};
    command.commandType = CommandType::SetRecordEnabled;
    command.voiceId = voiceId;
    command.targetSampleTime = targetSampleTime;
    command.commandValue = enabled ? 1.0 : 0.0;
    return enqueueScheduledCommand(command);
}

Status Engine::scheduleCutToPositionAndRate(VoiceHandle handle,
                                            std::uint64_t targetSampleTime,
                                            Seconds targetPositionSeconds,
                                            double newHeadPlaybackRate) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }

    if (!scheduler_.scheduleCutCommand(voiceId, targetSampleTime, targetPositionSeconds, newHeadPlaybackRate)) {
        return Status {StatusCode::QueueOverflow};
    }

    return Status::okStatus();
}

Status Engine::setLoopBoundaries(VoiceHandle handle, Seconds startSeconds, Seconds endSeconds) noexcept {
    return scheduleSetLoopBoundaries(handle, blockStartSampleTime_, startSeconds, endSeconds);
}

Status Engine::setLoopBoundariesFromNormalizedRecordedStartStop(LoopHandle handle, Seconds start, Seconds stop) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    if (!(sampleRate_ > 0.0) || !std::isfinite(start) || !std::isfinite(stop)) {
        return Status {StatusCode::InvalidArgument};
    }

    const double clampedStart = std::clamp(static_cast<double>(start), 0.0, 1.0);
    const double clampedStop = std::clamp(static_cast<double>(stop), 0.0, 1.0);
    if (!(clampedStop > clampedStart)) {
        return Status {StatusCode::InvalidArgument};
    }

    const Voice& voice = voices_[voiceId.value];
    std::uint32_t referenceStartFrame = voice.loopStartFrame();
    std::uint32_t referenceEndFrame = voice.loopEndFrame();
    if (voice.hasRecordedReferenceSpan()) {
        const std::uint32_t recordedReferenceStartFrame = voice.recordedReferenceStartFrame();
        const std::uint32_t recordedReferenceEndFrame = voice.recordedReferenceEndFrame();
        if (recordedReferenceEndFrame > recordedReferenceStartFrame) {
            referenceStartFrame = recordedReferenceStartFrame;
            referenceEndFrame = recordedReferenceEndFrame;
        }
    }

    if (referenceEndFrame <= referenceStartFrame) {
        return Status {StatusCode::InvalidState};
    }

    const double referenceStartSeconds = static_cast<Seconds>(referenceStartFrame) / sampleRate_;
    const double referenceEndSeconds = static_cast<Seconds>(referenceEndFrame) / sampleRate_;
    const double referenceSpanSeconds = referenceEndSeconds - referenceStartSeconds;
    if (!(referenceSpanSeconds > 0.0)) {
        return Status {StatusCode::InvalidState};
    }

    const double mappedStartSeconds = referenceStartSeconds + (clampedStart * referenceSpanSeconds);
    const double mappedStopSeconds = referenceStartSeconds + (clampedStop * referenceSpanSeconds);
    return setLoopBoundaries(handle,
                             static_cast<Seconds>(mappedStartSeconds),
                             static_cast<Seconds>(mappedStopSeconds));
}

Status Engine::setLoopLength(VoiceHandle handle, Seconds loopLengthSeconds) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    if (!(sampleRate_ > 0.0) || !(loopLengthSeconds > 0.0)) {
        return Status {StatusCode::InvalidArgument};
    }

    const Voice& voice = voices_[voiceId.value];
    const std::uint32_t loopStartFrame = voice.loopStartFrame();
    const std::uint64_t loopLengthFrames = static_cast<std::uint64_t>(std::llround(loopLengthSeconds * sampleRate_));
    if (loopLengthFrames == 0) {
        return Status {StatusCode::InvalidArgument};
    }

    const std::uint64_t loopEndFrame = static_cast<std::uint64_t>(loopStartFrame) + loopLengthFrames;
    if (loopEndFrame > voice.bufferFrames() || loopEndFrame > std::numeric_limits<std::uint32_t>::max()) {
        return Status {StatusCode::InvalidArgument};
    }

    const Seconds startSeconds = static_cast<Seconds>(loopStartFrame) / sampleRate_;
    const Seconds endSeconds = static_cast<Seconds>(loopEndFrame) / sampleRate_;
    return setLoopBoundaries(handle, startSeconds, endSeconds);
}

Status Engine::setLoopStartKeepingLength(VoiceHandle handle, Seconds loopStartSeconds) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    if (!(sampleRate_ > 0.0) || !(loopStartSeconds >= 0.0)) {
        return Status {StatusCode::InvalidArgument};
    }

    const Voice& voice = voices_[voiceId.value];
    const std::uint32_t currentStartFrame = voice.loopStartFrame();
    const std::uint32_t currentEndFrame = voice.loopEndFrame();
    if (currentEndFrame <= currentStartFrame) {
        return Status {StatusCode::InvalidState};
    }

    const std::uint64_t loopLengthFrames = static_cast<std::uint64_t>(currentEndFrame - currentStartFrame);
    const std::uint32_t bufferFrames = voice.bufferFrames();
    if (loopLengthFrames > bufferFrames) {
        return Status {StatusCode::InvalidState};
    }

    std::uint64_t requestedStartFrame =
        static_cast<std::uint64_t>(std::llround(loopStartSeconds * sampleRate_));
    const std::uint64_t maxStartFrame = static_cast<std::uint64_t>(bufferFrames) - loopLengthFrames;
    if (requestedStartFrame > maxStartFrame) {
        requestedStartFrame = maxStartFrame;
    }

    const std::uint64_t requestedEndFrame = requestedStartFrame + loopLengthFrames;
    const Seconds startSeconds = static_cast<Seconds>(requestedStartFrame) / sampleRate_;
    const Seconds endSeconds = static_cast<Seconds>(requestedEndFrame) / sampleRate_;
    return setLoopBoundaries(handle, startSeconds, endSeconds);
}

Status Engine::initLoop(VoiceHandle handle, Seconds loopStartSeconds, Seconds loopLengthSeconds) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    if (!(sampleRate_ > 0.0) || !(loopStartSeconds >= 0.0) || !(loopLengthSeconds > 0.0)) {
        return Status {StatusCode::InvalidArgument};
    }

    const Voice& voice = voices_[voiceId.value];
    const std::uint64_t loopStartFrames = static_cast<std::uint64_t>(std::llround(loopStartSeconds * sampleRate_));
    const std::uint64_t loopLengthFrames = static_cast<std::uint64_t>(std::llround(loopLengthSeconds * sampleRate_));
    if (loopLengthFrames == 0 || loopStartFrames > voice.bufferFrames() || loopLengthFrames > voice.bufferFrames()) {
        return Status {StatusCode::InvalidArgument};
    }
    const std::uint64_t loopEndFrames = loopStartFrames + loopLengthFrames;
    if (loopEndFrames > voice.bufferFrames()) {
        return Status {StatusCode::InvalidArgument};
    }

    const Status stopRecordStatus = setRecordEnabled(handle, false);
    if (!stopRecordStatus.ok()) {
        return stopRecordStatus;
    }

    const Status stopPlaybackStatus = setPlaybackEnabled(handle, false);
    if (!stopPlaybackStatus.ok()) {
        return stopPlaybackStatus;
    }

    const Status loopEnabledStatus = setLoopEnabled(handle, true);
    if (!loopEnabledStatus.ok()) {
        return loopEnabledStatus;
    }

    const Seconds startSeconds = static_cast<Seconds>(loopStartFrames) / sampleRate_;
    const Seconds endSeconds = static_cast<Seconds>(loopEndFrames) / sampleRate_;
    const Status boundariesStatus = setLoopBoundaries(handle, startSeconds, endSeconds);
    if (!boundariesStatus.ok()) {
        return boundariesStatus;
    }

    return cutToPositionSeconds(handle, startSeconds);
}

Status Engine::loadLoopAudio(LoopHandle handle, const LoopAudioData& data) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    if (data.left == nullptr || data.right == nullptr) {
        return Status {StatusCode::NullPointer};
    }
    if (data.frames == 0) {
        return Status {StatusCode::InvalidArgument};
    }

    Voice& voice = voices_[voiceId.value];
    if (data.frames > voice.bufferFrames()) {
        return Status {StatusCode::InvalidArgument};
    }

    Status applied = setRecordEnabled(handle, false);
    if (!applied.ok()) {
        return applied;
    }
    applied = setPlaybackEnabled(handle, false);
    if (!applied.ok()) {
        return applied;
    }
    applied = setLoopEnabled(handle, true);
    if (!applied.ok()) {
        return applied;
    }

    applied = voice.loadAudioData(data.left, data.right, data.frames);
    if (!applied.ok()) {
        return applied;
    }
    const Seconds sourceSampleRate = data.sourceSampleRate > 0.0 ? data.sourceSampleRate : sampleRate_;
    voice.setBasePlaybackRate(sourceSampleRate / sampleRate_);

    applied = loopEditing_->setLoopRegion(voiceId, 0, data.frames);
    if (!applied.ok()) {
        return applied;
    }
    const Seconds loadedEndSeconds = static_cast<Seconds>(data.frames) / sampleRate_;
    applied = setLoopBoundaries(handle, 0.0, loadedEndSeconds);
    if (!applied.ok()) {
        return applied;
    }
    applied = loopEditing_->setRecordedBounds(voiceId, 0, data.frames);
    if (!applied.ok()) {
        return applied;
    }

    (void)voiceRegistry_->setSavedPosition(handle, 0.0, blockStartSampleTime_);
    return Status::okStatus();
}

Status Engine::loadLoopDump(LoopHandle handle, const LoopDumpData& dump) noexcept {
    const LoopDumpMetadata& metadata = dump.metadata;
    const std::uint32_t sourceSampleRateHz = metadata.sourceSampleRateHz > 0 ? metadata.sourceSampleRateHz
                                                                              : metadata.sampleRateHz;
    if (dump.left == nullptr || dump.right == nullptr) {
        return Status {StatusCode::NullPointer};
    }
    if (dump.frames == 0 || metadata.sampleRateHz == 0 || sourceSampleRateHz == 0) {
        return Status {StatusCode::InvalidArgument};
    }
    if (metadata.recordedEndFrame <= metadata.recordedStartFrame || metadata.loopEndFrame <= metadata.loopStartFrame) {
        return Status {StatusCode::InvalidArgument};
    }
    if (metadata.loopStartFrame < metadata.recordedStartFrame || metadata.loopEndFrame > metadata.recordedEndFrame) {
        return Status {StatusCode::InvalidArgument};
    }

    LoopDumpFrameMapping frameMapping {};
    const Status mappingStatus = resolveLoopDumpFrameMapping(metadata, dump.frames, frameMapping);
    if (!mappingStatus.ok()) {
        return mappingStatus;
    }

    const Status loadStatus = loadLoopAudio(
        handle,
        LoopAudioData {dump.left, dump.right, dump.frames, static_cast<Seconds>(sourceSampleRateHz)});
    if (!loadStatus.ok()) {
        return loadStatus;
    }

    VoiceId voiceId {};
    const Status resolveStatus = resolveVoiceId(handle, voiceId);
    if (!resolveStatus.ok()) {
        return resolveStatus;
    }

    Status applied = loopEditing_->setLoopRegion(voiceId, frameMapping.loopStartFrame, frameMapping.loopEndFrame);
    if (!applied.ok()) {
        return applied;
    }
    const Seconds loopStartSeconds = static_cast<Seconds>(frameMapping.loopStartFrame) / sampleRate_;
    const Seconds loopEndSeconds = static_cast<Seconds>(frameMapping.loopEndFrame) / sampleRate_;
    applied = setLoopBoundaries(handle, loopStartSeconds, loopEndSeconds);
    if (!applied.ok()) {
        return applied;
    }
    applied = loopEditing_->setRecordedBounds(voiceId, frameMapping.recordedStartFrame, frameMapping.recordedEndFrame);
    if (!applied.ok()) {
        return applied;
    }

    (void)voiceRegistry_->setSavedPosition(handle, loopStartSeconds, blockStartSampleTime_);
    return Status::okStatus();
}

Status Engine::scheduleSetLoopBoundaries(VoiceHandle handle,
                                         std::uint64_t targetSampleTime,
                                         Seconds startSeconds,
                                         Seconds endSeconds) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    if (!(sampleRate_ > 0.0) || startSeconds < 0.0 || endSeconds <= startSeconds) {
        return Status {StatusCode::InvalidArgument};
    }

    ScheduledCommand command {};
    command.commandType = CommandType::SetLoopBoundaries;
    command.voiceId = voiceId;
    command.targetSampleTime = targetSampleTime;
    command.loopBoundariesPayload.startSeconds = startSeconds;
    command.loopBoundariesPayload.endSeconds = endSeconds;
    return enqueueScheduledCommand(command);
}

Result<Engine::LoopBoundaries> Engine::getLoopBoundaries(VoiceHandle handle) const noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return Result<LoopBoundaries>::failure(status.code);
    }

    const auto boundariesFrames = loopEditing_->getLoopBoundaries(voiceId);
    if (!boundariesFrames.ok()) {
        return Result<LoopBoundaries>::failure(boundariesFrames.status().code);
    }

    const LoopEditing::LoopBoundaries frames = boundariesFrames.value();
    LoopBoundaries boundaries {};
    boundaries.startSeconds = static_cast<Seconds>(frames.startFrame) / sampleRate_;
    boundaries.endSeconds = static_cast<Seconds>(frames.endFrame) / sampleRate_;
    return Result<LoopBoundaries>::success(boundaries);
}

Result<Engine::NormalizedRecordedLoopBoundaries> Engine::getLoopBoundariesNormalizedToRecordedSpan(
    VoiceHandle handle) const noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return Result<NormalizedRecordedLoopBoundaries>::failure(status.code);
    }

    const auto boundaries = getLoopBoundaries(handle);
    if (!boundaries.ok()) {
        return Result<NormalizedRecordedLoopBoundaries>::failure(boundaries.status().code);
    }

    const Voice& voice = voices_[voiceId.value];
    double referenceStartSeconds = boundaries.value().startSeconds;
    double referenceEndSeconds = boundaries.value().endSeconds;
    if (voice.hasRecordedReferenceSpan()) {
        const std::uint32_t recordedStartFrame = voice.recordedReferenceStartFrame();
        const std::uint32_t recordedEndFrame = voice.recordedReferenceEndFrame();
        if (recordedEndFrame > recordedStartFrame) {
            referenceStartSeconds = static_cast<Seconds>(recordedStartFrame) / sampleRate_;
            referenceEndSeconds = static_cast<Seconds>(recordedEndFrame) / sampleRate_;
        }
    }

    const double referenceLength = referenceEndSeconds - referenceStartSeconds;
    if (!(referenceLength > 0.0)) {
        return Result<NormalizedRecordedLoopBoundaries>::failure(StatusCode::InvalidState);
    }

    NormalizedRecordedLoopBoundaries normalized {};
    normalized.start = (boundaries.value().startSeconds - referenceStartSeconds) / referenceLength;
    normalized.end = (boundaries.value().endSeconds - referenceStartSeconds) / referenceLength;
    return Result<NormalizedRecordedLoopBoundaries>::success(normalized);
}

Status Engine::scheduleExtendLoop(VoiceHandle handle,
                                  std::uint64_t targetSampleTime,
                                  std::uint32_t additionalFrames,
                                  LoopEditing::InsufficientSourcePolicy insufficientSourcePolicy) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    return loopEditing_->scheduleExtendLoop(voiceId, targetSampleTime, additionalFrames, insufficientSourcePolicy);
}

Status Engine::scheduleCopyLoop(VoiceHandle sourceHandle,
                                VoiceHandle destinationHandle,
                                std::uint64_t targetSampleTime) noexcept {
    VoiceId sourceVoiceId {};
    Status status = resolveVoiceId(sourceHandle, sourceVoiceId);
    if (!status.ok()) {
        return status;
    }

    VoiceId destinationVoiceId {};
    status = resolveVoiceId(destinationHandle, destinationVoiceId);
    if (!status.ok()) {
        return status;
    }

    return loopEditing_->scheduleCopyLoop(sourceVoiceId, destinationVoiceId, targetSampleTime);
}

Status Engine::exportLoopSnapshot(VoiceHandle handle,
                                  const std::string& wavPath,
                                  const std::string& jsonPath) const noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return initStatus;
    }
    if (wavPath.empty() || jsonPath.empty()) {
        return Status {StatusCode::InvalidArgument};
    }

    VoiceId voiceId {};
    const Status resolveStatus = resolveVoiceId(handle, voiceId);
    if (!resolveStatus.ok()) {
        return resolveStatus;
    }

    const auto snapshotResult = loopEditing_->captureExportSnapshot(voiceId);
    if (!snapshotResult.ok()) {
        return Status {snapshotResult.status().code};
    }

    const LoopEditing::ExportSnapshot snapshot = snapshotResult.value();
    const Status wavStatus = writeStereoPcmWav(wavPath, snapshot.audioLeft, snapshot.audioRight, sampleRate_);
    if (!wavStatus.ok()) {
        return wavStatus;
    }
    const Seconds sourceSampleRate = sampleRate_ * voices_[voiceId.value].basePlaybackRate();
    return writeLoopExportMetadataJson(jsonPath, snapshot, sampleRate_, sourceSampleRate);
}

Result<LoopEditing::CompletedOperation> Engine::processNextPendingLoopEditingJob() noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return Result<LoopEditing::CompletedOperation>::failure(initStatus.code);
    }
    return loopEditing_->processNextPendingJob();
}

Result<std::size_t> Engine::pendingLoopEditingJobCount() const noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return Result<std::size_t>::failure(initStatus.code);
    }
    return Result<std::size_t>::success(loopEditing_->pendingJobCount());
}

Status Engine::cutToPositionSeconds(VoiceHandle handle, Seconds targetPositionSeconds) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }

    voices_[voiceId.value].cutToPositionAndRate(targetPositionSeconds, voices_[voiceId.value].activeHeadPlaybackRate());
    const Status snapshotStatus =
        voiceRegistry_->setSavedPosition(handle, targetPositionSeconds, blockStartSampleTime_);
    if (!snapshotStatus.ok()) {
        return snapshotStatus;
    }
    return Status::okStatus();
}

Status Engine::cutToNormalizedPosition(VoiceHandle handle, Seconds normalizedPosition) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    const Status cutStatus = voices_[voiceId.value].cutToNormalizedPosition(normalizedPosition);
    if (!cutStatus.ok()) {
        return cutStatus;
    }
    const Status snapshotStatus = voiceRegistry_->setSavedPosition(
        handle, voices_[voiceId.value].activeHeadPositionSeconds(), blockStartSampleTime_);
    if (!snapshotStatus.ok()) {
        return snapshotStatus;
    }
    return Status::okStatus();
}

Status Engine::cutToNormalizedRecordedPosition(LoopHandle handle, Seconds normalizedPosition) noexcept {
    if (!std::isfinite(normalizedPosition)) {
        return Status {StatusCode::InvalidArgument};
    }

    const auto boundaries = getLoopBoundaries(handle);
    if (!boundaries.ok()) {
        return boundaries.status();
    }

    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }

    const Voice& voice = voices_[voiceId.value];
    double referenceStartSeconds = boundaries.value().startSeconds;
    double referenceEndSeconds = boundaries.value().endSeconds;
    if (voice.hasRecordedReferenceSpan()) {
        const std::uint32_t recordedStartFrame = voice.recordedReferenceStartFrame();
        const std::uint32_t recordedEndFrame = voice.recordedReferenceEndFrame();
        if (recordedEndFrame > recordedStartFrame) {
            referenceStartSeconds = static_cast<Seconds>(recordedStartFrame) / sampleRate_;
            referenceEndSeconds = static_cast<Seconds>(recordedEndFrame) / sampleRate_;
        }
    }

    const double referenceLength = referenceEndSeconds - referenceStartSeconds;
    if (!(referenceLength > 0.0)) {
        return Status {StatusCode::InvalidState};
    }

    const double clampedNormalized = std::clamp(static_cast<double>(normalizedPosition), 0.0, 1.0);
    const Seconds targetSeconds = referenceStartSeconds + (clampedNormalized * referenceLength);
    return cutToPositionSeconds(handle, targetSeconds);
}

Result<Seconds> Engine::getPosition(VoiceHandle handle) const noexcept {
    // Thread-safe position query for host/UI callers.
    return getSavedPosition(handle);
}

Result<Seconds> Engine::getActivePosition(VoiceHandle handle) const noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return Result<Seconds>::failure(status.code);
    }
    return Result<Seconds>::success(voices_[voiceId.value].activeHeadPositionSeconds());
}

Result<Seconds> Engine::getSavedPosition(VoiceHandle handle) const noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return Result<Seconds>::failure(initStatus.code);
    }
    const auto snapshot = voiceRegistry_->getSavedPosition(handle);
    if (!snapshot.ok()) {
        return Result<Seconds>::failure(snapshot.status().code);
    }
    return Result<Seconds>::success(snapshot.value().positionSeconds);
}

Result<Seconds> Engine::getLoopLength(VoiceHandle handle) const noexcept {
    const auto boundaries = getLoopBoundaries(handle);
    if (!boundaries.ok()) {
        return Result<Seconds>::failure(boundaries.status().code);
    }
    return Result<Seconds>::success(boundaries.value().endSeconds - boundaries.value().startSeconds);
}

Status Engine::setPhaseQuantizationInterval(VoiceHandle handle, Seconds seconds) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    phaseQuantizationIntervalSecondsByVoice_[voiceId.value] = clampPhaseQuantizationIntervalSeconds(seconds);
    return Status::okStatus();
}

Status Engine::setPhaseOffsetSeconds(VoiceHandle handle, Seconds offsetSeconds) noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }
    phaseQuantizationOffsetSecondsByVoice_[voiceId.value] = offsetSeconds;
    return Status::okStatus();
}

Result<Seconds> Engine::getQuantizedPhase(VoiceHandle handle) const noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return Result<Seconds>::failure(status.code);
    }

    const Seconds active = voices_[voiceId.value].activeHeadPositionSeconds();
    const Seconds interval = phaseQuantizationIntervalSecondsByVoice_[voiceId.value];
    const Seconds offset = phaseQuantizationOffsetSecondsByVoice_[voiceId.value];
    if (interval <= 0.0) {
        return Result<Seconds>::success(active);
    }

    const double normalized = (active - offset) / interval;
    const Seconds quantized = offset + std::round(normalized) * interval;
    return Result<Seconds>::success(quantized);
}

Result<std::size_t> Engine::popEvents(EventRecord* destination, std::size_t maxEvents) noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return Result<std::size_t>::failure(initStatus.code);
    }
    if (maxEvents > 0 && destination == nullptr) {
        return Result<std::size_t>::failure(StatusCode::NullPointer);
    }

    const std::size_t eventCount = scheduler_.popEvents(destination, maxEvents);
    return Result<std::size_t>::success(eventCount);
}

Status Engine::processBlock(const DeinterleavedProcessContext& context) noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return initStatus;
    }

    if (context.numFrames == 0) {
        return Status::okStatus();
    }

    if (context.inputLeft == nullptr || context.inputRight == nullptr
        || context.outputLeft == nullptr || context.outputRight == nullptr) {
        return Status {StatusCode::NullPointer};
    }

    if (context.numFrames > maxBlockFrames_) {
        return Status {StatusCode::InvalidArgument};
    }

    commandDispatchStatus_ = Status::okStatus();
    (void)scheduler_.executeScheduledCommandsForBlock(blockStartSampleTime_,
                                                      context.numFrames,
                                                      &Engine::executeScheduledCommand,
                                                      this);
    if (!commandDispatchStatus_.ok()) {
        return commandDispatchStatus_;
    }

    const std::size_t frameCount = static_cast<std::size_t>(context.numFrames);
    const std::size_t activeSampleCount = static_cast<std::size_t>(maxVoices_) * frameCount;

    // sourceOutputLeft_/Right_ are NOT zeroed here: the routing matrix reads them
    // for within-block one-sample-delayed loop-to-loop routing. Retaining the previous
    // block's voice outputs lets every frame get real source data (one block delayed).
    // Active voices overwrite their region during voice processing below.
    std::fill(recordMixLeft_.begin(), recordMixLeft_.begin() + activeSampleCount, 0.0);
    std::fill(recordMixRight_.begin(), recordMixRight_.begin() + activeSampleCount, 0.0);

    for (std::uint32_t voiceIndex = 0; voiceIndex < maxVoices_; ++voiceIndex) {
        const std::size_t base = static_cast<std::size_t>(voiceIndex) * static_cast<std::size_t>(maxBlockFrames_);
        sourceOutputLeftByVoice_[voiceIndex] = sourceOutputLeft_.data() + base;
        sourceOutputRightByVoice_[voiceIndex] = sourceOutputRight_.data() + base;
        recordMixLeftByVoice_[voiceIndex] = recordMixLeft_.data() + base;
        recordMixRightByVoice_[voiceIndex] = recordMixRight_.data() + base;
    }

    for (std::uint32_t frame = 0; frame < context.numFrames; ++frame) {
        const double inputAmp = inputAmplitudeSmoother_.nextSample();
        inputToLoopsLeft_[frame] = context.inputLeft[frame] * inputAmp;
        inputToLoopsRight_[frame] = context.inputRight[frame] * inputAmp;
        dryGainByFrame_[frame] = dryAmplitudeSmoother_.nextSample();
        wetGainByFrame_[frame] = wetAmplitudeSmoother_.nextSample();
    }

    activeVoiceIndicesScratch_.clear();
    for (std::uint32_t voiceIndex = 0; voiceIndex < maxVoices_; ++voiceIndex) {
        if (activeVoices_[voiceIndex]) {
            activeVoiceIndicesScratch_.push_back(voiceIndex);
        }
    }
    const std::uint32_t noActiveVoicesSentinel = 0;
    const std::uint32_t* const activeVoiceIndicesPtr =
        activeVoiceIndicesScratch_.empty() ? &noActiveVoicesSentinel : activeVoiceIndicesScratch_.data();

    Status status = routingMatrix_->processBlock(blockStartSampleTime_,
                                                 context.numFrames,
                                                 inputToLoopsLeft_.data(),
                                                 inputToLoopsRight_.data(),
                                                 sourceOutputLeftByVoice_.data(),
                                                 sourceOutputRightByVoice_.data(),
                                                 recordMixLeftByVoice_.data(),
                                                 recordMixRightByVoice_.data(),
                                                 activeVoiceIndicesPtr,
                                                 static_cast<std::uint32_t>(activeVoiceIndicesScratch_.size()));
    if (!status.ok()) {
        return status;
    }

    std::fill(context.outputLeft, context.outputLeft + context.numFrames, 0.0);
    std::fill(context.outputRight, context.outputRight + context.numFrames, 0.0);

    fxBus_.beginBlock(frameCount);

    for (std::uint32_t voiceIndex = 0; voiceIndex < maxVoices_; ++voiceIndex) {
        if (!activeVoices_[voiceIndex]) {
            const std::size_t base = static_cast<std::size_t>(voiceIndex) * static_cast<std::size_t>(maxBlockFrames_);
            std::fill(sourceOutputLeft_.data() + base, sourceOutputLeft_.data() + base + frameCount, 0.0);
            std::fill(sourceOutputRight_.data() + base, sourceOutputRight_.data() + base + frameCount, 0.0);
            continue;
        }

        Voice& voice = voices_[voiceIndex];
        voice.setTimelineStartSample(blockStartSampleTime_);

        Voice::ProcessContext voiceContext {};
        voiceContext.inputLeft = inputToLoopsLeft_.data();
        voiceContext.inputRight = inputToLoopsRight_.data();
        voiceContext.recordMixLeft = recordMixLeftByVoice_[voiceIndex];
        voiceContext.recordMixRight = recordMixRightByVoice_[voiceIndex];
        voiceContext.outputLeft = sourceOutputLeft_.data() + static_cast<std::size_t>(voiceIndex) * maxBlockFrames_;
        voiceContext.outputRight = sourceOutputRight_.data() + static_cast<std::size_t>(voiceIndex) * maxBlockFrames_;
        voiceContext.numFrames = context.numFrames;

        status = voice.processBlock(voiceContext);
        if (!status.ok()) {
            return status;
        }

        const VoiceId voiceId {voiceIndex};
        status = loopEditing_->setRecordedBounds(voiceId, voice.recordedStartFrame(), voice.recordedEndFrame());
        if (!status.ok()) {
            return status;
        }
        status = fxBus_.tapPostOutput(voiceId,
                                      voiceContext.outputLeft,
                                      voiceContext.outputRight,
                                      frameCount);
        if (!status.ok()) {
            return status;
        }

        for (std::uint32_t frame = 0; frame < context.numFrames; ++frame) {
            context.outputLeft[frame] += voiceContext.outputLeft[frame];
            context.outputRight[frame] += voiceContext.outputRight[frame];
        }

        const auto handleResult = voiceRegistry_->getHandleForVoiceId(voiceId);
        if (handleResult.ok()) {
            (void)voiceRegistry_->setSavedPosition(handleResult.value(),
                                                   voice.displayHeadPositionSeconds(),
                                                   blockStartSampleTime_ + context.numFrames);
        }
    }

    routingMatrix_->saveDelayedSources(sourceOutputLeftByVoice_.data(),
                                       sourceOutputRightByVoice_.data(),
                                       context.numFrames);

    status = fxBus_.mixReverbReturnIntoOutput(context.outputLeft, context.outputRight, frameCount);
    if (!status.ok()) {
        return status;
    }

    for (std::uint32_t frame = 0; frame < context.numFrames; ++frame) {
        const double wetLeft = context.outputLeft[frame] * wetGainByFrame_[frame];
        const double wetRight = context.outputRight[frame] * wetGainByFrame_[frame];
        const double dryLeft = inputToLoopsLeft_[frame] * dryGainByFrame_[frame];
        const double dryRight = inputToLoopsRight_[frame] * dryGainByFrame_[frame];
        context.outputLeft[frame] = wetLeft + dryLeft;
        context.outputRight[frame] = wetRight + dryRight;
    }

    blockStartSampleTime_ += context.numFrames;
    return Status::okStatus();
}

Status Engine::processBlockInterleaved(const InterleavedProcessContext& context) noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return initStatus;
    }

    if (context.numFrames == 0) {
        return Status::okStatus();
    }

    if (context.inputInterleaved == nullptr || context.outputInterleaved == nullptr) {
        return Status {StatusCode::NullPointer};
    }

    if (context.numFrames > maxBlockFrames_) {
        return Status {StatusCode::InvalidArgument};
    }

    for (std::uint32_t frame = 0; frame < context.numFrames; ++frame) {
        const std::size_t index = static_cast<std::size_t>(frame) * 2;
        interleavedInputLeft_[frame] = context.inputInterleaved[index];
        interleavedInputRight_[frame] = context.inputInterleaved[index + 1];
    }

    DeinterleavedProcessContext deinterleavedContext {};
    deinterleavedContext.inputLeft = interleavedInputLeft_.data();
    deinterleavedContext.inputRight = interleavedInputRight_.data();
    deinterleavedContext.outputLeft = interleavedOutputLeft_.data();
    deinterleavedContext.outputRight = interleavedOutputRight_.data();
    deinterleavedContext.numFrames = context.numFrames;

    const Status processStatus = processBlock(deinterleavedContext);
    if (!processStatus.ok()) {
        return processStatus;
    }

    for (std::uint32_t frame = 0; frame < context.numFrames; ++frame) {
        const std::size_t index = static_cast<std::size_t>(frame) * 2;
        context.outputInterleaved[index] = interleavedOutputLeft_[frame];
        context.outputInterleaved[index + 1] = interleavedOutputRight_[frame];
    }

    return Status::okStatus();
}

void Engine::executeScheduledCommand(const ScheduledCommand& command,
                                     std::uint32_t sampleOffsetInBlock,
                                     void* userData) noexcept {
    auto* engine = static_cast<Engine*>(userData);
    if (engine == nullptr) {
        return;
    }
    engine->dispatchScheduledCommand(command, sampleOffsetInBlock);
}

void Engine::dispatchScheduledCommand(const ScheduledCommand& command, std::uint32_t sampleOffsetInBlock) noexcept {
    if (command.commandType == CommandType::ExtendLoop || command.commandType == CommandType::CopyLoop) {
        const Status status = loopEditing_->executeScheduledCommand(command, sampleOffsetInBlock);
        setCommandDispatchStatus(status);
        return;
    }

    if (!isValidVoiceId(command.voiceId) || !activeVoices_[command.voiceId.value]) {
        setCommandDispatchStatus(Status {StatusCode::InvalidVoiceId});
        return;
    }

    Voice& voice = voices_[command.voiceId.value];

    switch (command.commandType) {
    case CommandType::SetRecordEnabled:
        voice.setRecordEnabled(command.commandValue >= 0.5);
        break;
    case CommandType::SetPlaybackEnabled:
        voice.setPlaybackEnabled(command.commandValue >= 0.5);
        break;
    case CommandType::CutToPositionAndRate:
        voice.cutToPositionAndRate(command.cutPayload.targetPositionSeconds,
                                   command.cutPayload.newHeadPlaybackRate);
        break;
    case CommandType::SetLoopBoundaries: {
        const std::int64_t startFrame = static_cast<std::int64_t>(std::llround(command.loopBoundariesPayload.startSeconds
                                                                                * sampleRate_));
        const std::int64_t endFrame = static_cast<std::int64_t>(std::llround(command.loopBoundariesPayload.endSeconds
                                                                              * sampleRate_));
        if (startFrame < 0 || endFrame <= startFrame
            || static_cast<std::uint64_t>(endFrame) > static_cast<std::uint64_t>(voice.bufferFrames())) {
            setCommandDispatchStatus(Status {StatusCode::InvalidArgument});
            break;
        }

        const std::uint32_t loopStartFrame = static_cast<std::uint32_t>(startFrame);
        const std::uint32_t loopEndFrame = static_cast<std::uint32_t>(endFrame);

        Status status = voice.setLoopBoundariesFrames(loopStartFrame, loopEndFrame);
        if (!status.ok()) {
            setCommandDispatchStatus(status);
            break;
        }

        status = loopEditing_->setLoopBoundaries(command.voiceId, loopStartFrame, loopEndFrame);
        if (!status.ok()) {
            setCommandDispatchStatus(status);
            break;
        }

        EventRecord event {};
        event.eventType = EventType::LoopBoundariesChanged;
        event.voiceId = command.voiceId;
        event.sampleOffsetInBlock = sampleOffsetInBlock;
        event.absoluteSampleTime = blockStartSampleTime_ + static_cast<std::uint64_t>(sampleOffsetInBlock);
        if (!scheduler_.emitEvent(event)) {
            setCommandDispatchStatus(Status {StatusCode::QueueOverflow});
        }
        break;
    }
    case CommandType::NoOp:
    case CommandType::ExtendLoop:
    case CommandType::CopyLoop:
        break;
    }
}

void Engine::setCommandDispatchStatus(Status status) noexcept {
    if (!commandDispatchStatus_.ok()) {
        return;
    }
    if (!status.ok()) {
        commandDispatchStatus_ = status;
    }
}

Status Engine::requireInitialized() const noexcept {
    if (!initialized_) {
        return Status {StatusCode::InvalidState};
    }
    return Status::okStatus();
}

Status Engine::resolveVoiceId(VoiceHandle handle, VoiceId& voiceId) const noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return initStatus;
    }

    if (!voiceRegistry_->isHandleActive(handle)) {
        return Status {StatusCode::InvalidVoiceId};
    }

    voiceId = handle.voiceId;
    return Status::okStatus();
}

Status Engine::enqueueScheduledCommand(const ScheduledCommand& command) noexcept {
    if (!scheduler_.scheduleCommand(command)) {
        return Status {StatusCode::QueueOverflow};
    }
    return Status::okStatus();
}

bool Engine::isValidVoiceId(VoiceId voiceId) const noexcept {
    return voiceId.isValid() && voiceId.value < maxVoices_;
}

Status Engine::writeStereoPcmWav(const std::string& wavPath,
                                 const std::vector<AudioSample>& left,
                                 const std::vector<AudioSample>& right,
                                 Seconds sampleRate) noexcept {
    if (wavPath.empty() || left.size() != right.size() || !(sampleRate > 0.0)) {
        return Status {StatusCode::InvalidArgument};
    }

    const std::uint64_t frameCount = static_cast<std::uint64_t>(left.size());
    const std::uint64_t channelCount = 2;
    const std::uint64_t bytesPerSample = sizeof(float);
    const std::uint64_t dataSize64 = frameCount * channelCount * bytesPerSample;
    const std::uint64_t riffSize64 = 36 + dataSize64;
    if (dataSize64 > std::numeric_limits<std::uint32_t>::max()
        || riffSize64 > std::numeric_limits<std::uint32_t>::max()) {
        return Status {StatusCode::CapacityExceeded};
    }

    std::ofstream output(wavPath, std::ios::binary | std::ios::trunc);
    if (!output.good()) {
        return Status {StatusCode::InvalidArgument};
    }

    const std::uint32_t sampleRateHz = static_cast<std::uint32_t>(std::llround(sampleRate));
    const std::uint16_t audioFormat = 3;  // IEEE float
    const std::uint16_t channels = 2;
    const std::uint16_t bitsPerSample = 32;
    const std::uint16_t blockAlign = static_cast<std::uint16_t>(channels * (bitsPerSample / 8));
    const std::uint32_t byteRate = sampleRateHz * blockAlign;

    output.write("RIFF", 4);
    writeLittleEndian(output, static_cast<std::uint32_t>(riffSize64));
    output.write("WAVE", 4);
    output.write("fmt ", 4);
    writeLittleEndian(output, static_cast<std::uint32_t>(16));
    writeLittleEndian(output, audioFormat);
    writeLittleEndian(output, channels);
    writeLittleEndian(output, sampleRateHz);
    writeLittleEndian(output, byteRate);
    writeLittleEndian(output, blockAlign);
    writeLittleEndian(output, bitsPerSample);
    output.write("data", 4);
    writeLittleEndian(output, static_cast<std::uint32_t>(dataSize64));

    for (std::size_t i = 0; i < left.size(); ++i) {
        const float sampleLeft = static_cast<float>(left[i]);
        const float sampleRight = static_cast<float>(right[i]);
        writeLittleEndian(output, sampleLeft);
        writeLittleEndian(output, sampleRight);
    }

    if (!output.good()) {
        return Status {StatusCode::InvalidState};
    }
    return Status::okStatus();
}

Status Engine::writeLoopExportMetadataJson(const std::string& jsonPath,
                                           const LoopEditing::ExportSnapshot& snapshot,
                                           Seconds sampleRate,
                                           Seconds sourceSampleRate) noexcept {
    if (jsonPath.empty() || !(sampleRate > 0.0) || !(sourceSampleRate > 0.0)) {
        return Status {StatusCode::InvalidArgument};
    }

    const std::uint32_t preRollFrames = snapshot.loopStartFrame > snapshot.recordedStartFrame
                                            ? snapshot.loopStartFrame - snapshot.recordedStartFrame
                                            : 0;
    const std::uint32_t postRollFrames = snapshot.recordedEndFrame > snapshot.loopEndFrame
                                             ? snapshot.recordedEndFrame - snapshot.loopEndFrame
                                             : 0;

    nlohmann::json metadata = {
        {"loopStartSeconds", static_cast<double>(snapshot.loopStartFrame) / sampleRate},
        {"loopEndSeconds", static_cast<double>(snapshot.loopEndFrame) / sampleRate},
        {"loopStartFrame", snapshot.loopStartFrame},
        {"loopEndFrame", snapshot.loopEndFrame},
        {"recordedStartFrame", snapshot.recordedStartFrame},
        {"recordedEndFrame", snapshot.recordedEndFrame},
        {"preRollFrames", preRollFrames},
        {"postRollFrames", postRollFrames},
        {"sampleRateHz", static_cast<std::uint32_t>(std::llround(sampleRate))},
        {"sourceSampleRateHz", static_cast<std::uint32_t>(std::llround(sourceSampleRate))}
    };

    std::ofstream output(jsonPath, std::ios::trunc);
    if (!output.good()) {
        return Status {StatusCode::InvalidArgument};
    }

    output << metadata.dump(2) << '\n';
    if (!output.good()) {
        return Status {StatusCode::InvalidState};
    }
    return Status::okStatus();
}

Status Engine::setSendBusInternal(VoiceHandle handle, double value, std::uint32_t busIndex) noexcept {
    VoiceId voiceId {};
    Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return status;
    }

    if (busIndex == 1) {
        voices_[voiceId.value].setSendBus1(value);
        return fxBus_.setSendBus1(voiceId, value);
    }
    if (busIndex == 2) {
        voices_[voiceId.value].setSendBus2(value);
        return fxBus_.setSendBus2(voiceId, value);
    }
    if (busIndex == 3) {
        voices_[voiceId.value].setSendBus3(value);
        return fxBus_.setSendBus3(voiceId, value);
    }
    return Status {StatusCode::InvalidArgument};
}

Result<ControlValue> Engine::getSendBusInternal(VoiceHandle handle, std::uint32_t busIndex) const noexcept {
    VoiceId voiceId {};
    const Status status = resolveVoiceId(handle, voiceId);
    if (!status.ok()) {
        return Result<ControlValue>::failure(status.code);
    }

    const auto gains = fxBus_.getSendBusGains(voiceId);
    if (!gains.ok()) {
        return Result<ControlValue>::failure(gains.status().code);
    }

    if (busIndex == 1) {
        return Result<ControlValue>::success(gains.value().sendBus1);
    }
    if (busIndex == 2) {
        return Result<ControlValue>::success(gains.value().sendBus2);
    }
    if (busIndex == 3) {
        return Result<ControlValue>::success(gains.value().sendBus3);
    }
    return Result<ControlValue>::failure(StatusCode::InvalidArgument);
}

Status Engine::setGlobalDbInternal(double value, double& targetDb, LinearSmoother& smoother) noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return initStatus;
    }
    if (std::isnan(value)) {
        return Status {StatusCode::InvalidArgument};
    }
    targetDb = clampGlobalDb(value);
    smoother.setTarget(dbToAmplitude(targetDb));
    return Status::okStatus();
}

Status Engine::setGlobalLagTimeInternal(Seconds lagTimeSeconds, LinearSmoother& smoother) noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return initStatus;
    }
    if (std::isnan(lagTimeSeconds) || lagTimeSeconds < 0.0) {
        return Status {StatusCode::InvalidArgument};
    }
    smoother.setRampSeconds(lagTimeSeconds, sampleRate_);
    return Status::okStatus();
}

Result<ControlValue> Engine::getGlobalDbInternal(double value) const noexcept {
    const Status initStatus = requireInitialized();
    if (!initStatus.ok()) {
        return Result<ControlValue>::failure(initStatus.code);
    }
    return Result<ControlValue>::success(value);
}

double Engine::clampGlobalDb(double db) noexcept {
    if (std::isinf(db) && db < 0.0) {
        return -std::numeric_limits<double>::infinity();
    }
    if (db > kGlobalDbMax) {
        return kGlobalDbMax;
    }
    return db;
}

double Engine::dbToAmplitude(double db) noexcept {
    if (std::isinf(db) && db < 0.0) {
        return 0.0;
    }
    return std::pow(10.0, db / 20.0);
}

}  // namespace oooo
