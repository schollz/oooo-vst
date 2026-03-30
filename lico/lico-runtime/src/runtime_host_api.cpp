#include "lico/runtime_host_api.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace lico {
namespace {

class DefaultRuntimeHostApi final : public RuntimeHostApi {
 public:
  RuntimeHostResult<int> createLoop(const LoopSpec& spec) override {
    const int id = nextLoopId_++;
    LoopState state;
    state.loopId = id;
    state.seconds = spec.seconds;
    state.allocSeconds = spec.seconds;
    state.fade = spec.fade;
    state.pre = spec.pre;
    state.preSlew = spec.preSlew;
    state.rec = spec.rec;
    state.recSlew = spec.recSlew;
    state.db = spec.db;
    state.dbSlew = spec.dbSlew;
    state.pan = spec.pan;
    state.panSlew = spec.panSlew;
    state.rvSend = spec.rvSend;
    state.panLfoPeriod = spec.panLfoPeriod;
    state.panLfoMin = spec.panLfoMin;
    state.panLfoMax = spec.panLfoMax;
    state.panLfoActive = spec.panLfoActive;
    state.dbLfoPeriod = spec.dbLfoPeriod;
    state.dbLfoMin = spec.dbLfoMin;
    state.dbLfoMax = spec.dbLfoMax;
    state.dbLfoActive = spec.dbLfoActive;
    state.lengthLfoPeriod = spec.lengthLfoPeriod;
    state.lengthLfoMin = spec.lengthLfoMin;
    state.lengthLfoMax = spec.lengthLfoMax;
    state.lengthLfoActive = spec.lengthLfoActive;
    state.startLfoPeriod = spec.startLfoPeriod;
    state.startLfoMin = spec.startLfoMin;
    state.startLfoMax = spec.startLfoMax;
    state.startLfoActive = spec.startLfoActive;
    state.rate = spec.rate;
    state.rateLfoPeriod = spec.rateLfoPeriod;
    state.rateLfoMin = spec.rateLfoMin;
    state.rateLfoMax = spec.rateLfoMax;
    state.rateLfoActive = spec.rateLfoActive;
    loops_.emplace(id, state);
    return RuntimeHostResult<int>::success(id);
  }

  RuntimeHostResult<int> duplicateLoop(int loopId) override {
    const auto it = loops_.find(loopId);
    if (it == loops_.end()) {
      return RuntimeHostResult<int>::failure("invalid loop_id");
    }

    const int id = nextLoopId_++;
    LoopState state = it->second;
    state.loopId = id;
    loops_.emplace(id, std::move(state));
    return RuntimeHostResult<int>::success(id);
  }

  RuntimeHostStatus deleteLoop(int loopId) override {
    const auto it = loops_.find(loopId);
    if (it == loops_.end()) {
      return RuntimeHostStatus::failure("invalid loop_id");
    }
    loops_.erase(it);
    return RuntimeHostStatus::success();
  }

  RuntimeHostStatus clearLoop(int loopId) override {
    const auto it = loops_.find(loopId);
    if (it == loops_.end()) {
      return RuntimeHostStatus::failure("invalid loop_id");
    }
    // No audio backing in the default adapter; this validates shape only.
    (void)it;
    return RuntimeHostStatus::success();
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
    auto it = loops_.find(loopId);
    if (it == loops_.end()) {
      return RuntimeHostStatus::failure("invalid loop_id");
    }
    LoopState& state = it->second;
    if (props.seconds.has_value()) {
      state.seconds = *props.seconds;
    }
    if (props.fade.has_value()) {
      state.fade = *props.fade;
    }
    if (props.pre.has_value()) {
      state.pre = *props.pre;
    }
    if (props.preSlew.has_value()) {
      state.preSlew = *props.preSlew;
    }
    if (props.rec.has_value()) {
      state.rec = *props.rec;
    }
    if (props.recSlew.has_value()) {
      state.recSlew = *props.recSlew;
    }
    if (props.db.has_value()) {
      state.db = *props.db;
    }
    if (props.dbSlew.has_value()) {
      state.dbSlew = *props.dbSlew;
    }
    if (props.pan.has_value()) {
      state.pan = *props.pan;
    }
    if (props.panSlew.has_value()) {
      state.panSlew = *props.panSlew;
    }
    if (props.rvSend.has_value()) {
      state.rvSend = *props.rvSend;
    }
    if (props.panLfoPeriod.has_value()) {
      state.panLfoPeriod = *props.panLfoPeriod;
    }
    if (props.panLfoMin.has_value()) {
      state.panLfoMin = *props.panLfoMin;
    }
    if (props.panLfoMax.has_value()) {
      state.panLfoMax = *props.panLfoMax;
    }
    if (props.panLfoActive.has_value()) {
      state.panLfoActive = *props.panLfoActive;
    }
    if (props.dbLfoPeriod.has_value()) {
      state.dbLfoPeriod = *props.dbLfoPeriod;
    }
    if (props.dbLfoMin.has_value()) {
      state.dbLfoMin = *props.dbLfoMin;
    }
    if (props.dbLfoMax.has_value()) {
      state.dbLfoMax = *props.dbLfoMax;
    }
    if (props.dbLfoActive.has_value()) {
      state.dbLfoActive = *props.dbLfoActive;
    }
    if (props.lengthLfoPeriod.has_value()) {
      state.lengthLfoPeriod = *props.lengthLfoPeriod;
    }
    if (props.lengthLfoMin.has_value()) {
      state.lengthLfoMin = *props.lengthLfoMin;
    }
    if (props.lengthLfoMax.has_value()) {
      state.lengthLfoMax = *props.lengthLfoMax;
    }
    if (props.lengthLfoActive.has_value()) {
      state.lengthLfoActive = *props.lengthLfoActive;
    }
    if (props.startLfoPeriod.has_value()) {
      state.startLfoPeriod = *props.startLfoPeriod;
    }
    if (props.startLfoMin.has_value()) {
      state.startLfoMin = *props.startLfoMin;
    }
    if (props.startLfoMax.has_value()) {
      state.startLfoMax = *props.startLfoMax;
    }
    if (props.startLfoActive.has_value()) {
      state.startLfoActive = *props.startLfoActive;
    }
    if (props.rate.has_value()) {
      state.rate = *props.rate;
    }
    if (props.rateLfoPeriod.has_value()) {
      state.rateLfoPeriod = *props.rateLfoPeriod;
    }
    if (props.rateLfoMin.has_value()) {
      state.rateLfoMin = *props.rateLfoMin;
    }
    if (props.rateLfoMax.has_value()) {
      state.rateLfoMax = *props.rateLfoMax;
    }
    if (props.rateLfoActive.has_value()) {
      state.rateLfoActive = *props.rateLfoActive;
    }
    return RuntimeHostStatus::success();
  }

  RuntimeHostResult<LoopState> getLoop(int loopId) override {
    const auto it = loops_.find(loopId);
    if (it == loops_.end()) {
      return RuntimeHostResult<LoopState>::failure("invalid loop_id");
    }
    return RuntimeHostResult<LoopState>::success(it->second);
  }

  RuntimeHostStatus setLoopRecording(int loopId, bool on) override {
    auto it = loops_.find(loopId);
    if (it == loops_.end()) {
      return RuntimeHostStatus::failure("invalid loop_id");
    }
    it->second.recording = on;
    return RuntimeHostStatus::success();
  }

  RuntimeHostStatus setLoopPlaying(int loopId, bool on) override {
    auto it = loops_.find(loopId);
    if (it == loops_.end()) {
      return RuntimeHostStatus::failure("invalid loop_id");
    }
    it->second.playing = on;
    return RuntimeHostStatus::success();
  }

  RuntimeHostStatus jumpLoopSeconds(int loopId, double seconds) override {
    auto it = loops_.find(loopId);
    if (it == loops_.end()) {
      return RuntimeHostStatus::failure("invalid loop_id");
    }
    const double loopLength = it->second.seconds;
    if (loopLength > 0.0 && std::isfinite(seconds)) {
      double normalized = std::fmod(seconds / loopLength, 1.0);
      if (normalized < 0.0) {
        normalized += 1.0;
      }
      it->second.posNorm = normalized;
      it->second.pos = normalized * loopLength;
    } else {
      it->second.pos = seconds;
    }
    return RuntimeHostStatus::success();
  }

  RuntimeHostStatus jumpLoopNormalized(int loopId, double normalized) override {
    auto it = loops_.find(loopId);
    if (it == loops_.end()) {
      return RuntimeHostStatus::failure("invalid loop_id");
    }
    it->second.posNorm = normalized;
    if (it->second.seconds > 0.0) {
      it->second.pos = normalized * it->second.seconds;
    }
    return RuntimeHostStatus::success();
  }

  RuntimeHostResult<double> setBpm(double bpm) override {
    if (!(bpm > 0.0)) {
      return RuntimeHostResult<double>::failure("bpm must be > 0");
    }
    engine_.bpm = bpm;
    return RuntimeHostResult<double>::success(engine_.bpm);
  }

  RuntimeHostResult<double> getBpm() const override {
    return RuntimeHostResult<double>::success(engine_.bpm);
  }

  RuntimeHostStatus setEngine(const EngineProps& props) override {
    if (props.inDb.has_value()) {
      engine_.inDb = *props.inDb;
    }
    if (props.dryDb.has_value()) {
      engine_.dryDb = *props.dryDb;
    }
    if (props.wetDb.has_value()) {
      engine_.wetDb = *props.wetDb;
    }
    if (props.inDbSlew.has_value()) {
      engine_.inDbSlew = *props.inDbSlew;
    }
    if (props.dryDbSlew.has_value()) {
      engine_.dryDbSlew = *props.dryDbSlew;
    }
    if (props.wetDbSlew.has_value()) {
      engine_.wetDbSlew = *props.wetDbSlew;
    }
    if (props.rvPredelay.has_value()) {
      engine_.rvPredelay = *props.rvPredelay;
    }
    if (props.rvPredelaySlew.has_value()) {
      engine_.rvPredelaySlew = *props.rvPredelaySlew;
    }
    if (props.rvIn.has_value()) {
      engine_.rvIn = *props.rvIn;
    }
    if (props.rvInSlew.has_value()) {
      engine_.rvInSlew = *props.rvInSlew;
    }
    if (props.rvLpf.has_value()) {
      engine_.rvLpf = *props.rvLpf;
    }
    if (props.rvLpfSlew.has_value()) {
      engine_.rvLpfSlew = *props.rvLpfSlew;
    }
    if (props.rvHpf.has_value()) {
      engine_.rvHpf = *props.rvHpf;
    }
    if (props.rvHpfSlew.has_value()) {
      engine_.rvHpfSlew = *props.rvHpfSlew;
    }
    if (props.rvDamp.has_value()) {
      engine_.rvDamp = *props.rvDamp;
    }
    if (props.rvDampSlew.has_value()) {
      engine_.rvDampSlew = *props.rvDampSlew;
    }
    if (props.rvModFreq.has_value()) {
      engine_.rvModFreq = *props.rvModFreq;
    }
    if (props.rvModFreqSlew.has_value()) {
      engine_.rvModFreqSlew = *props.rvModFreqSlew;
    }
    if (props.rvModDepth.has_value()) {
      engine_.rvModDepth = *props.rvModDepth;
    }
    if (props.rvModDepthSlew.has_value()) {
      engine_.rvModDepthSlew = *props.rvModDepthSlew;
    }
    return RuntimeHostStatus::success();
  }

  RuntimeHostResult<EngineState> getEngine() const override {
    return RuntimeHostResult<EngineState>::success(engine_);
  }

 private:
  int nextLoopId_ = 1;
  std::unordered_map<int, LoopState> loops_;
  EngineState engine_;
};

}  // namespace

std::unique_ptr<RuntimeHostApi> makeDefaultRuntimeHostApi() {
  return std::make_unique<DefaultRuntimeHostApi>();
}

#ifndef LICO_ENABLE_ENGINE_BRIDGE
std::unique_ptr<RuntimeHostApi> makeEngineRuntimeHostApi() {
  return nullptr;
}
#endif

}  // namespace lico
