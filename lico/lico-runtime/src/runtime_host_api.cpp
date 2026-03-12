#include "lico/runtime_host_api.hpp"

#include <algorithm>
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
    loops_.emplace(id, state);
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
    it->second.pos = seconds;
    return RuntimeHostStatus::success();
  }

  RuntimeHostStatus jumpLoopNormalized(int loopId, double normalized) override {
    auto it = loops_.find(loopId);
    if (it == loops_.end()) {
      return RuntimeHostStatus::failure("invalid loop_id");
    }
    it->second.posNorm = normalized;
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
