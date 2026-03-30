#include "lico/runtime_host_api.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "oooo/Engine.h"

namespace lico {
namespace {

std::string statusToString(oooo::StatusCode code) {
  switch (code) {
    case oooo::StatusCode::Ok:
      return "ok";
    case oooo::StatusCode::InvalidArgument:
      return "invalid_argument";
    case oooo::StatusCode::InvalidVoiceId:
      return "invalid_voice_id";
    case oooo::StatusCode::CapacityExceeded:
      return "capacity_exceeded";
    case oooo::StatusCode::NullPointer:
      return "null_pointer";
    case oooo::StatusCode::QueueOverflow:
      return "queue_overflow";
    case oooo::StatusCode::InvalidState:
      return "invalid_state";
  }
  return "unknown_status";
}

RuntimeHostStatus toHostStatus(oooo::Status status) {
  if (status.ok()) {
    return RuntimeHostStatus::success();
  }
  return RuntimeHostStatus::failure(statusToString(status.code));
}

double wrapPhase01(double phase) {
  if (!std::isfinite(phase)) {
    return 0.0;
  }
  double wrapped = std::fmod(phase, 1.0);
  if (wrapped < 0.0) {
    wrapped += 1.0;
  }
  return wrapped;
}

class EngineRuntimeHostApi final : public RuntimeHostApi {
 public:
  EngineRuntimeHostApi() {
    oooo::Engine::Configuration config;
    config.sampleRate = kSampleRate;
    config.maxVoices = kMaxVoices;
    config.maxBlockFrames = kMaxBlockFrames;
    const auto status = engine_.initialize(config);
    initialized_ = status.ok();
    if (!initialized_) {
      initError_ = statusToString(status.code);
    } else {
      // Mirror engine defaults where known.
      engineState_.bpm = 120.0;
      engineState_.inDb = 0.0;
      engineState_.dryDb = -std::numeric_limits<double>::infinity();
      engineState_.wetDb = 0.0;
      engineState_.rvPredelay = 0.0;
      engineState_.rvIn = 0.0;
      engineState_.rvLpf = 0.0;
      engineState_.rvHpf = 0.0;
      engineState_.rvDamp = 0.0;
      engineState_.rvModFreq = 0.0;
      engineState_.rvModDepth = 0.0;
    }
  }

  RuntimeHostResult<int> createLoop(const LoopSpec& spec) override {
    if (!initialized_) {
      return RuntimeHostResult<int>::failure(initError_);
    }
    if (!(spec.seconds > 0.0)) {
      return RuntimeHostResult<int>::failure("seconds must be > 0");
    }

    const std::uint32_t loopFrames =
        static_cast<std::uint32_t>(std::max(1.0, std::ceil(spec.seconds * kSampleRate)));
    const std::uint32_t bufferFrames = std::max(loopFrames * 2u, loopFrames + kMaxBlockFrames);

    LoopStorage storage;
    storage.left.assign(bufferFrames, 0.0);
    storage.right.assign(bufferFrames, 0.0);

    oooo::Engine::LoopConfiguration config;
    config.bufferLeft = storage.left.data();
    config.bufferRight = storage.right.data();
    config.bufferFrames = bufferFrames;
    config.initialLengthSeconds = spec.seconds;
    config.crossfadeTimeSeconds = 0.01;
    config.mainInputLeftGain = 1.0;
    config.mainInputRightGain = 1.0;
    config.inputWriteGain = spec.rec;
    config.bufferKeepGain = spec.pre;

    const auto createResult = engine_.createLoop(config);
    if (!createResult.ok()) {
      return RuntimeHostResult<int>::failure(statusToString(createResult.status().code));
    }

    const int loopId = nextLoopId_++;
    storage.handle = createResult.value();
    storage.state.loopId = loopId;
    storage.state.seconds = spec.seconds;
    storage.state.allocSeconds = static_cast<double>(bufferFrames) / kSampleRate;
    storage.state.fade = spec.fade;
    storage.state.pre = spec.pre;
    storage.state.preSlew = spec.preSlew;
    storage.state.rec = spec.rec;
    storage.state.recSlew = spec.recSlew;
    storage.state.db = spec.db;
    storage.state.dbSlew = spec.dbSlew;
    storage.state.pan = spec.pan;
    storage.state.panSlew = spec.panSlew;
    storage.state.rvSend = spec.rvSend;
    storage.state.panLfoPeriod = spec.panLfoPeriod;
    storage.state.panLfoMin = spec.panLfoMin;
    storage.state.panLfoMax = spec.panLfoMax;
    storage.state.panLfoActive = spec.panLfoActive;
    storage.state.dbLfoPeriod = spec.dbLfoPeriod;
    storage.state.dbLfoMin = spec.dbLfoMin;
    storage.state.dbLfoMax = spec.dbLfoMax;
    storage.state.dbLfoActive = spec.dbLfoActive;
    storage.state.lengthLfoPeriod = spec.lengthLfoPeriod;
    storage.state.lengthLfoMin = spec.lengthLfoMin;
    storage.state.lengthLfoMax = spec.lengthLfoMax;
    storage.state.lengthLfoActive = spec.lengthLfoActive;
    storage.state.startLfoPeriod = spec.startLfoPeriod;
    storage.state.startLfoMin = spec.startLfoMin;
    storage.state.startLfoMax = spec.startLfoMax;
    storage.state.startLfoActive = spec.startLfoActive;
    storage.state.rate = spec.rate;
    storage.state.rateLfoPeriod = spec.rateLfoPeriod;
    storage.state.rateLfoMin = spec.rateLfoMin;
    storage.state.rateLfoMax = spec.rateLfoMax;
    storage.state.rateLfoActive = spec.rateLfoActive;

    loops_.emplace(loopId, std::move(storage));
    LoopProps props;
    props.fade = spec.fade;
    props.preSlew = spec.preSlew;
    props.recSlew = spec.recSlew;
    props.db = spec.db;
    props.dbSlew = spec.dbSlew;
    props.pan = spec.pan;
    props.panSlew = spec.panSlew;
    props.rvSend = spec.rvSend;
    props.panLfoPeriod = spec.panLfoPeriod;
    props.panLfoMin = spec.panLfoMin;
    props.panLfoMax = spec.panLfoMax;
    props.panLfoActive = spec.panLfoActive;
    props.dbLfoPeriod = spec.dbLfoPeriod;
    props.dbLfoMin = spec.dbLfoMin;
    props.dbLfoMax = spec.dbLfoMax;
    props.dbLfoActive = spec.dbLfoActive;
    props.lengthLfoPeriod = spec.lengthLfoPeriod;
    props.lengthLfoMin = spec.lengthLfoMin;
    props.lengthLfoMax = spec.lengthLfoMax;
    props.lengthLfoActive = spec.lengthLfoActive;
    props.startLfoPeriod = spec.startLfoPeriod;
    props.startLfoMin = spec.startLfoMin;
    props.startLfoMax = spec.startLfoMax;
    props.startLfoActive = spec.startLfoActive;
    props.rate = spec.rate;
    props.rateLfoPeriod = spec.rateLfoPeriod;
    props.rateLfoMin = spec.rateLfoMin;
    props.rateLfoMax = spec.rateLfoMax;
    props.rateLfoActive = spec.rateLfoActive;
    const auto setStatus = setLoop(loopId, props);
    if (!setStatus.ok) {
      const auto handle = loops_[loopId].handle;
      loops_.erase(loopId);
      (void)engine_.destroyLoop(handle);
      return RuntimeHostResult<int>::failure(setStatus.error);
    }
    return RuntimeHostResult<int>::success(loopId);
  }

  RuntimeHostResult<int> duplicateLoop(int loopId) override {
    if (!initialized_) {
      return RuntimeHostResult<int>::failure(initError_);
    }

    auto* source = findLoop(loopId);
    if (!source) {
      return RuntimeHostResult<int>::failure("invalid loop_id");
    }

    const auto sourceSnapshot = engine_.getLoopSnapshot(source->handle);
    if (!sourceSnapshot.ok()) {
      return RuntimeHostResult<int>::failure(statusToString(sourceSnapshot.status().code));
    }
    const auto snapshot = sourceSnapshot.value();
    const auto sourceHandle = source->handle;
    const LoopState sourceState = source->state;
    const std::vector<double> sourceLeft = source->left;
    const std::vector<double> sourceRight = source->right;

    const std::size_t sourceFrameCount = std::min(sourceLeft.size(), sourceRight.size());
    if (sourceFrameCount == 0) {
      return RuntimeHostResult<int>::failure("invalid_loop_buffer");
    }
    const double duplicatedAllocSeconds = sourceState.allocSeconds > 0.0
        ? sourceState.allocSeconds
        : (static_cast<double>(sourceFrameCount) / kSampleRate);

    LoopStorage storage;
    storage.left.assign(sourceFrameCount, 0.0);
    storage.right.assign(sourceFrameCount, 0.0);

    oooo::Engine::LoopConfiguration config;
    config.bufferLeft = storage.left.data();
    config.bufferRight = storage.right.data();
    config.bufferFrames = static_cast<std::uint32_t>(sourceFrameCount);
    config.initialLengthSeconds = sourceState.seconds > 0.0 ? sourceState.seconds : snapshot.loopLengthSeconds;
    config.crossfadeTimeSeconds = 0.01;
    config.mainInputLeftGain = 1.0;
    config.mainInputRightGain = 1.0;
    config.inputWriteGain = sourceState.rec;
    config.bufferKeepGain = sourceState.pre;

    const auto created = engine_.createLoop(config);
    if (!created.ok()) {
      return RuntimeHostResult<int>::failure(statusToString(created.status().code));
    }

    const int duplicatedLoopId = nextLoopId_++;
    storage.handle = created.value();
    storage.state = sourceState;
    storage.state.loopId = duplicatedLoopId;
    storage.state.seconds = sourceState.seconds > 0.0 ? sourceState.seconds : snapshot.loopLengthSeconds;
    storage.state.allocSeconds = duplicatedAllocSeconds;
    loops_.emplace(duplicatedLoopId, std::move(storage));

    auto rollbackDuplicate = [this, duplicatedLoopId]() {
      const auto it = loops_.find(duplicatedLoopId);
      if (it == loops_.end()) {
        return;
      }
      const auto handle = it->second.handle;
      loops_.erase(it);
      (void)engine_.destroyLoop(handle);
    };

    auto* duplicated = findLoop(duplicatedLoopId);
    if (!duplicated) {
      rollbackDuplicate();
      return RuntimeHostResult<int>::failure("duplicate_loop_missing");
    }

    const auto loadStatus = engine_.loadLoopAudio(
        duplicated->handle,
        oooo::Engine::LoopAudioData {
            sourceLeft.data(),
            sourceRight.data(),
            static_cast<std::uint32_t>(sourceFrameCount),
            kSampleRate});
    if (!loadStatus.ok()) {
      rollbackDuplicate();
      return RuntimeHostResult<int>::failure(statusToString(loadStatus.code));
    }

    LoopProps props;
    props.seconds = sourceState.seconds > 0.0 ? sourceState.seconds : snapshot.loopLengthSeconds;
    props.fade = sourceState.fade;
    props.pre = sourceState.pre;
    props.preSlew = sourceState.preSlew;
    props.rec = sourceState.rec;
    props.recSlew = sourceState.recSlew;
    props.db = sourceState.db;
    props.dbSlew = sourceState.dbSlew;
    props.pan = sourceState.pan;
    props.panSlew = sourceState.panSlew;
    props.rvSend = sourceState.rvSend;
    props.panLfoPeriod = sourceState.panLfoPeriod;
    props.panLfoMin = sourceState.panLfoMin;
    props.panLfoMax = sourceState.panLfoMax;
    props.panLfoActive = sourceState.panLfoActive;
    props.dbLfoPeriod = sourceState.dbLfoPeriod;
    props.dbLfoMin = sourceState.dbLfoMin;
    props.dbLfoMax = sourceState.dbLfoMax;
    props.dbLfoActive = sourceState.dbLfoActive;
    props.lengthLfoPeriod = sourceState.lengthLfoPeriod;
    props.lengthLfoMin = sourceState.lengthLfoMin;
    props.lengthLfoMax = sourceState.lengthLfoMax;
    props.lengthLfoActive = sourceState.lengthLfoActive;
    props.startLfoPeriod = sourceState.startLfoPeriod;
    props.startLfoMin = sourceState.startLfoMin;
    props.startLfoMax = sourceState.startLfoMax;
    props.startLfoActive = sourceState.startLfoActive;
    props.rate = sourceState.rate;
    props.rateLfoPeriod = sourceState.rateLfoPeriod;
    props.rateLfoMin = sourceState.rateLfoMin;
    props.rateLfoMax = sourceState.rateLfoMax;
    props.rateLfoActive = sourceState.rateLfoActive;

    const auto setStatus = setLoop(duplicatedLoopId, props);
    if (!setStatus.ok) {
      rollbackDuplicate();
      return RuntimeHostResult<int>::failure(setStatus.error);
    }

    const auto sourceBoundaries = engine_.getLoopBoundaries(sourceHandle);
    if (sourceBoundaries.ok()) {
      const auto boundaryStatus =
          engine_.setLoopBoundaries(duplicated->handle, sourceBoundaries.value().startSeconds,
                                    sourceBoundaries.value().endSeconds);
      if (!boundaryStatus.ok()) {
        rollbackDuplicate();
        return RuntimeHostResult<int>::failure(statusToString(boundaryStatus.code));
      }
    }

    const auto cutStatus = engine_.cutToPositionSeconds(duplicated->handle, snapshot.positionSeconds);
    if (!cutStatus.ok()) {
      rollbackDuplicate();
      return RuntimeHostResult<int>::failure(statusToString(cutStatus.code));
    }

    if (snapshot.isPlaying) {
      const auto playStatus = engine_.commandLoop(duplicated->handle, oooo::Engine::LoopCommand::StartPlayback);
      if (!playStatus.ok()) {
        rollbackDuplicate();
        return RuntimeHostResult<int>::failure(statusToString(playStatus.code));
      }
    }

    if (snapshot.isRecording) {
      const auto recordStatus = engine_.commandLoop(duplicated->handle, oooo::Engine::LoopCommand::StartRecording);
      if (!recordStatus.ok()) {
        rollbackDuplicate();
        return RuntimeHostResult<int>::failure(statusToString(recordStatus.code));
      }
    }

    duplicated = findLoop(duplicatedLoopId);
    if (duplicated) {
      duplicated->state.playing = snapshot.isPlaying;
      duplicated->state.recording = snapshot.isRecording;
      duplicated->state.pos = snapshot.positionSeconds;
      duplicated->state.posNorm = snapshot.normalizedHeadPosition;
      duplicated->state.seconds = sourceState.seconds > 0.0 ? sourceState.seconds : snapshot.loopLengthSeconds;
      duplicated->state.allocSeconds = duplicatedAllocSeconds;
    }

    return RuntimeHostResult<int>::success(duplicatedLoopId);
  }

  RuntimeHostStatus deleteLoop(int loopId) override {
    auto it = loops_.find(loopId);
    if (it == loops_.end()) {
      return RuntimeHostStatus::failure("invalid loop_id");
    }
    const auto status = engine_.destroyLoop(it->second.handle);
    if (!status.ok()) {
      return toHostStatus(status);
    }
    loops_.erase(it);
    return RuntimeHostStatus::success();
  }

  RuntimeHostStatus clearLoop(int loopId) override {
    auto* storage = findLoop(loopId);
    if (!storage) {
      return RuntimeHostStatus::failure("invalid loop_id");
    }
    return toHostStatus(engine_.clearLoopAudio(storage->handle));
  }

  RuntimeHostResult<std::vector<int>> listLoops() override {
    std::vector<int> ids;
    ids.reserve(loops_.size());
    for (const auto& pair : loops_) {
      ids.push_back(pair.first);
    }
    std::sort(ids.begin(), ids.end());
    return RuntimeHostResult<std::vector<int>>::success(std::move(ids));
  }

  RuntimeHostStatus setLoop(int loopId, const LoopProps& props) override {
    auto* storage = findLoop(loopId);
    if (!storage) {
      return RuntimeHostStatus::failure("invalid loop_id");
    }

    if (props.seconds.has_value()) {
      const auto s = engine_.setLoopLength(storage->handle, *props.seconds);
      if (!s.ok()) {
        return toHostStatus(s);
      }
      storage->state.seconds = *props.seconds;
    }
    if (props.fade.has_value()) {
      const auto s = engine_.setPostRollDurationSeconds(storage->handle, *props.fade);
      if (!s.ok()) {
        return toHostStatus(s);
      }
      storage->state.fade = *props.fade;
    }
    if (props.pre.has_value()) {
      const auto s = engine_.setBufferKeepGain(storage->handle, *props.pre);
      if (!s.ok()) {
        return toHostStatus(s);
      }
      storage->state.pre = *props.pre;
    }
    if (props.preSlew.has_value()) {
      const auto s = engine_.setBufferKeepGainSlewTime(storage->handle, *props.preSlew);
      if (!s.ok()) {
        return toHostStatus(s);
      }
      storage->state.preSlew = *props.preSlew;
    }
    if (props.rec.has_value()) {
      const auto s = engine_.setInputWriteGain(storage->handle, *props.rec);
      if (!s.ok()) {
        return toHostStatus(s);
      }
      storage->state.rec = *props.rec;
    }
    if (props.recSlew.has_value()) {
      const auto s = engine_.setInputWriteGainSlewTime(storage->handle, *props.recSlew);
      if (!s.ok()) {
        return toHostStatus(s);
      }
      storage->state.recSlew = *props.recSlew;
    }
    if (props.db.has_value()) {
      const auto s = engine_.setVolume(storage->handle, *props.db, storage->state.dbSlew);
      if (!s.ok()) {
        return toHostStatus(s);
      }
      storage->state.db = *props.db;
    }
    if (props.dbSlew.has_value()) {
      storage->state.dbSlew = *props.dbSlew;
      const auto s = engine_.setVolume(storage->handle, storage->state.db, storage->state.dbSlew);
      if (!s.ok()) {
        return toHostStatus(s);
      }
    }
    if (props.pan.has_value()) {
      const auto s = engine_.setPan(storage->handle, *props.pan, storage->state.panSlew);
      if (!s.ok()) {
        return toHostStatus(s);
      }
      storage->state.pan = *props.pan;
    }
    if (props.panSlew.has_value()) {
      storage->state.panSlew = *props.panSlew;
      const auto s = engine_.setPan(storage->handle, storage->state.pan, storage->state.panSlew);
      if (!s.ok()) {
        return toHostStatus(s);
      }
    }
    if (props.rvSend.has_value()) {
      const auto s = engine_.setSendReverb(storage->handle, *props.rvSend);
      if (!s.ok()) {
        return toHostStatus(s);
      }
      storage->state.rvSend = *props.rvSend;
    }
    if (props.panLfoPeriod.has_value()) {
      storage->state.panLfoPeriod = *props.panLfoPeriod;
    }
    if (props.panLfoMin.has_value()) {
      storage->state.panLfoMin = *props.panLfoMin;
    }
    if (props.panLfoMax.has_value()) {
      storage->state.panLfoMax = *props.panLfoMax;
    }
    if (props.panLfoActive.has_value()) {
      storage->state.panLfoActive = *props.panLfoActive;
    }
    if (props.dbLfoPeriod.has_value()) {
      storage->state.dbLfoPeriod = *props.dbLfoPeriod;
    }
    if (props.dbLfoMin.has_value()) {
      storage->state.dbLfoMin = *props.dbLfoMin;
    }
    if (props.dbLfoMax.has_value()) {
      storage->state.dbLfoMax = *props.dbLfoMax;
    }
    if (props.dbLfoActive.has_value()) {
      storage->state.dbLfoActive = *props.dbLfoActive;
    }
    if (props.lengthLfoPeriod.has_value()) {
      storage->state.lengthLfoPeriod = *props.lengthLfoPeriod;
    }
    if (props.lengthLfoMin.has_value()) {
      storage->state.lengthLfoMin = *props.lengthLfoMin;
    }
    if (props.lengthLfoMax.has_value()) {
      storage->state.lengthLfoMax = *props.lengthLfoMax;
    }
    if (props.lengthLfoActive.has_value()) {
      storage->state.lengthLfoActive = *props.lengthLfoActive;
    }
    if (props.startLfoPeriod.has_value()) {
      storage->state.startLfoPeriod = *props.startLfoPeriod;
    }
    if (props.startLfoMin.has_value()) {
      storage->state.startLfoMin = *props.startLfoMin;
    }
    if (props.startLfoMax.has_value()) {
      storage->state.startLfoMax = *props.startLfoMax;
    }
    if (props.startLfoActive.has_value()) {
      storage->state.startLfoActive = *props.startLfoActive;
    }
    if (props.rate.has_value()) {
      const auto s = engine_.setPlaybackRate(storage->handle, *props.rate);
      if (!s.ok()) {
        return toHostStatus(s);
      }
      storage->state.rate = *props.rate;
    }
    if (props.rateLfoPeriod.has_value()) {
      storage->state.rateLfoPeriod = *props.rateLfoPeriod;
    }
    if (props.rateLfoMin.has_value()) {
      storage->state.rateLfoMin = *props.rateLfoMin;
    }
    if (props.rateLfoMax.has_value()) {
      storage->state.rateLfoMax = *props.rateLfoMax;
    }
    if (props.rateLfoActive.has_value()) {
      storage->state.rateLfoActive = *props.rateLfoActive;
    }
    return RuntimeHostStatus::success();
  }

  RuntimeHostResult<LoopState> getLoop(int loopId) override {
    auto* storage = findLoop(loopId);
    if (!storage) {
      return RuntimeHostResult<LoopState>::failure("invalid loop_id");
    }
    const auto snapResult = engine_.getLoopSnapshot(storage->handle);
    if (!snapResult.ok()) {
      return RuntimeHostResult<LoopState>::failure(statusToString(snapResult.status().code));
    }
    LoopState state = storage->state;
    const auto snap = snapResult.value();
    state.playing = snap.isPlaying;
    state.recording = snap.isRecording;
    state.pos = snap.normalizedHeadPosition * snap.loopLengthSeconds;
    state.posNorm = snap.normalizedHeadPosition;
    state.seconds = storage->state.seconds;
    state.allocSeconds = storage->state.allocSeconds;
    return RuntimeHostResult<LoopState>::success(state);
  }

  RuntimeHostStatus setLoopRecording(int loopId, bool on) override {
    auto* storage = findLoop(loopId);
    if (!storage) {
      return RuntimeHostStatus::failure("invalid loop_id");
    }
    const auto s = engine_.commandLoop(
        storage->handle, on ? oooo::Engine::LoopCommand::StartRecording
                            : oooo::Engine::LoopCommand::StopRecording);
    if (!s.ok()) {
      return toHostStatus(s);
    }
    storage->state.recording = on;
    if (on) {
      storage->state.playing = true;
    }
    return RuntimeHostStatus::success();
  }

  RuntimeHostStatus setLoopPlaying(int loopId, bool on) override {
    auto* storage = findLoop(loopId);
    if (!storage) {
      return RuntimeHostStatus::failure("invalid loop_id");
    }
    const auto s = engine_.commandLoop(
        storage->handle, on ? oooo::Engine::LoopCommand::StartPlayback
                            : oooo::Engine::LoopCommand::StopPlayback);
    if (!s.ok()) {
      return toHostStatus(s);
    }
    storage->state.playing = on;
    return RuntimeHostStatus::success();
  }

  RuntimeHostStatus jumpLoopSeconds(int loopId, double seconds) override {
    auto* storage = findLoop(loopId);
    if (!storage) {
      return RuntimeHostStatus::failure("invalid loop_id");
    }
    const auto snap = engine_.getLoopSnapshot(storage->handle);
    if (!snap.ok()) {
      return RuntimeHostStatus::failure(statusToString(snap.status().code));
    }
    if (!(snap.value().loopLengthSeconds > 0.0)) {
      return RuntimeHostStatus::failure("invalid_state");
    }
    const double normalized = wrapPhase01(seconds / snap.value().loopLengthSeconds);
    const auto s = engine_.cutToNormalizedPosition(storage->handle, normalized);
    if (!s.ok()) {
      return toHostStatus(s);
    }
    storage->state.posNorm = normalized;
    storage->state.pos = normalized * snap.value().loopLengthSeconds;
    return RuntimeHostStatus::success();
  }

  RuntimeHostStatus jumpLoopNormalized(int loopId, double normalized) override {
    auto* storage = findLoop(loopId);
    if (!storage) {
      return RuntimeHostStatus::failure("invalid loop_id");
    }
    const auto s = engine_.cutToNormalizedPosition(storage->handle, normalized);
    if (!s.ok()) {
      return toHostStatus(s);
    }
    storage->state.posNorm = normalized;
    return RuntimeHostStatus::success();
  }

  RuntimeHostResult<double> setBpm(double bpm) override {
    if (!(bpm > 0.0)) {
      return RuntimeHostResult<double>::failure("bpm must be > 0");
    }
    engineState_.bpm = bpm;
    return RuntimeHostResult<double>::success(engineState_.bpm);
  }

  RuntimeHostResult<double> getBpm() const override {
    return RuntimeHostResult<double>::success(engineState_.bpm);
  }

  RuntimeHostStatus setEngine(const EngineProps& props) override {
    auto apply = [&](std::optional<double> value, auto fn, double& shadow) -> RuntimeHostStatus {
      if (!value.has_value()) {
        return RuntimeHostStatus::success();
      }
      const auto s = (engine_.*fn)(*value);
      if (!s.ok()) {
        return toHostStatus(s);
      }
      shadow = *value;
      return RuntimeHostStatus::success();
    };

    auto status = apply(props.inDb, &oooo::Engine::setInputDb, engineState_.inDb);
    if (!status.ok) {
      return status;
    }
    status = apply(props.dryDb, &oooo::Engine::setDryDb, engineState_.dryDb);
    if (!status.ok) {
      return status;
    }
    status = apply(props.wetDb, &oooo::Engine::setWetDb, engineState_.wetDb);
    if (!status.ok) {
      return status;
    }
    status = apply(props.inDbSlew, &oooo::Engine::setInputDbLagTime, engineState_.inDbSlew);
    if (!status.ok) {
      return status;
    }
    status = apply(props.dryDbSlew, &oooo::Engine::setDryDbLagTime, engineState_.dryDbSlew);
    if (!status.ok) {
      return status;
    }
    status = apply(props.wetDbSlew, &oooo::Engine::setWetDbLagTime, engineState_.wetDbSlew);
    if (!status.ok) {
      return status;
    }
    status = apply(props.rvPredelay, &oooo::Engine::setReverbPredelayMs, engineState_.rvPredelay);
    if (!status.ok) {
      return status;
    }
    status = apply(props.rvPredelaySlew, &oooo::Engine::setReverbPredelayLagTime, engineState_.rvPredelaySlew);
    if (!status.ok) {
      return status;
    }
    status = apply(props.rvIn, &oooo::Engine::setReverbInputAmountPercent, engineState_.rvIn);
    if (!status.ok) {
      return status;
    }
    status = apply(props.rvInSlew, &oooo::Engine::setReverbInputAmountLagTime, engineState_.rvInSlew);
    if (!status.ok) {
      return status;
    }
    status = apply(props.rvLpf, &oooo::Engine::setReverbInputLowpassCutoffHz, engineState_.rvLpf);
    if (!status.ok) {
      return status;
    }
    status = apply(props.rvLpfSlew, &oooo::Engine::setReverbInputLowpassLagTime, engineState_.rvLpfSlew);
    if (!status.ok) {
      return status;
    }
    status = apply(props.rvHpf, &oooo::Engine::setReverbInputHighpassCutoffHz, engineState_.rvHpf);
    if (!status.ok) {
      return status;
    }
    status = apply(props.rvHpfSlew, &oooo::Engine::setReverbInputHighpassLagTime, engineState_.rvHpfSlew);
    if (!status.ok) {
      return status;
    }
    status = apply(props.rvDamp, &oooo::Engine::setReverbDampingHz, engineState_.rvDamp);
    if (!status.ok) {
      return status;
    }
    status = apply(props.rvDampSlew, &oooo::Engine::setReverbDampingLagTime, engineState_.rvDampSlew);
    if (!status.ok) {
      return status;
    }
    status = apply(props.rvModFreq, &oooo::Engine::setReverbModulatorFrequencyHz, engineState_.rvModFreq);
    if (!status.ok) {
      return status;
    }
    status =
        apply(props.rvModFreqSlew, &oooo::Engine::setReverbModulatorFrequencyLagTime, engineState_.rvModFreqSlew);
    if (!status.ok) {
      return status;
    }
    status = apply(props.rvModDepth, &oooo::Engine::setReverbModulatorDepthMs, engineState_.rvModDepth);
    if (!status.ok) {
      return status;
    }
    return apply(props.rvModDepthSlew, &oooo::Engine::setReverbModulatorDepthLagTime,
                 engineState_.rvModDepthSlew);
  }

  RuntimeHostResult<EngineState> getEngine() const override {
    if (!initialized_) {
      return RuntimeHostResult<EngineState>::failure(initError_);
    }
    EngineState out = engineState_;

    const auto in = engine_.getInputDb();
    if (in.ok()) {
      out.inDb = in.value();
    }
    const auto dry = engine_.getDryDb();
    if (dry.ok()) {
      out.dryDb = dry.value();
    }
    const auto wet = engine_.getWetDb();
    if (wet.ok()) {
      out.wetDb = wet.value();
    }
    return RuntimeHostResult<EngineState>::success(out);
  }

 private:
  struct LoopStorage {
    oooo::Engine::LoopHandle handle;
    std::vector<double> left;
    std::vector<double> right;
    LoopState state;
  };

  LoopStorage* findLoop(int loopId) {
    const auto it = loops_.find(loopId);
    if (it == loops_.end()) {
      return nullptr;
    }
    return &it->second;
  }

  static constexpr double kSampleRate = 48000.0;
  static constexpr std::uint32_t kMaxVoices = 32;
  static constexpr std::uint32_t kMaxBlockFrames = 256;

  bool initialized_ = false;
  std::string initError_;
  int nextLoopId_ = 1;
  oooo::Engine engine_;
  EngineState engineState_;
  std::unordered_map<int, LoopStorage> loops_;
};

}  // namespace

std::unique_ptr<RuntimeHostApi> makeEngineRuntimeHostApi() {
  return std::make_unique<EngineRuntimeHostApi>();
}

}  // namespace lico
