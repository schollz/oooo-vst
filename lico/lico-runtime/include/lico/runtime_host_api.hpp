#pragma once

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace lico {

struct RuntimeHostStatus {
  bool ok = true;
  std::string error;

  static RuntimeHostStatus success() {
    return RuntimeHostStatus{true, ""};
  }

  static RuntimeHostStatus failure(std::string message) {
    return RuntimeHostStatus{false, std::move(message)};
  }
};

template <typename T>
struct RuntimeHostResult {
  bool ok = false;
  T value {};
  std::string error;

  static RuntimeHostResult<T> success(T v) {
    RuntimeHostResult<T> out;
    out.ok = true;
    out.value = std::move(v);
    return out;
  }

  static RuntimeHostResult<T> failure(std::string message) {
    RuntimeHostResult<T> out;
    out.ok = false;
    out.error = std::move(message);
    return out;
  }
};

struct LoopSpec {
  double seconds = 0.0;
  double fade = 0.0;
  double pre = 1.0;
  double preSlew = 0.0;
  double rec = 1.0;
  double recSlew = 0.0;
  double db = 0.0;
  double dbSlew = 0.0;
  double pan = 0.0;
  double panSlew = 0.0;
  double rvSend = 0.0;
  double panLfoPeriod = 2.0;
  double panLfoMin = 0.0;
  double panLfoMax = 0.0;
  bool panLfoActive = false;
  double dbLfoPeriod = 2.0;
  double dbLfoMin = 0.0;
  double dbLfoMax = 0.0;
  bool dbLfoActive = false;
  double lengthLfoPeriod = 2.0;
  double lengthLfoMin = 0.0;
  double lengthLfoMax = 0.0;
  bool lengthLfoActive = false;
  double startLfoPeriod = 2.0;
  double startLfoMin = 0.0;
  double startLfoMax = 0.0;
  bool startLfoActive = false;
  double rate = 1.0;
  double rateLfoPeriod = 2.0;
  double rateLfoMin = 1.0;
  double rateLfoMax = 1.0;
  bool rateLfoActive = false;
};

struct LoopProps {
  std::optional<double> seconds;
  std::optional<double> fade;
  std::optional<double> pre;
  std::optional<double> preSlew;
  std::optional<double> rec;
  std::optional<double> recSlew;
  std::optional<double> db;
  std::optional<double> dbSlew;
  std::optional<double> pan;
  std::optional<double> panSlew;
  std::optional<double> rvSend;
  std::optional<double> panLfoPeriod;
  std::optional<double> panLfoMin;
  std::optional<double> panLfoMax;
  std::optional<bool> panLfoActive;
  std::optional<double> dbLfoPeriod;
  std::optional<double> dbLfoMin;
  std::optional<double> dbLfoMax;
  std::optional<bool> dbLfoActive;
  std::optional<double> lengthLfoPeriod;
  std::optional<double> lengthLfoMin;
  std::optional<double> lengthLfoMax;
  std::optional<bool> lengthLfoActive;
  std::optional<double> startLfoPeriod;
  std::optional<double> startLfoMin;
  std::optional<double> startLfoMax;
  std::optional<bool> startLfoActive;
  std::optional<double> rate;
  std::optional<double> rateLfoPeriod;
  std::optional<double> rateLfoMin;
  std::optional<double> rateLfoMax;
  std::optional<bool> rateLfoActive;
};

struct LoopState {
  int loopId = 0;
  bool playing = false;
  bool recording = false;
  double pos = 0.0;
  double posNorm = 0.0;
  double seconds = 0.0;
  double allocSeconds = 0.0;
  double fade = 0.0;
  double pre = 1.0;
  double preSlew = 0.0;
  double rec = 1.0;
  double recSlew = 0.0;
  double db = 0.0;
  double dbSlew = 0.0;
  double pan = 0.0;
  double panSlew = 0.0;
  double rvSend = 0.0;
  double panLfoPeriod = 2.0;
  double panLfoMin = 0.0;
  double panLfoMax = 0.0;
  bool panLfoActive = false;
  double dbLfoPeriod = 2.0;
  double dbLfoMin = 0.0;
  double dbLfoMax = 0.0;
  bool dbLfoActive = false;
  double lengthLfoPeriod = 2.0;
  double lengthLfoMin = 0.0;
  double lengthLfoMax = 0.0;
  bool lengthLfoActive = false;
  double startLfoPeriod = 2.0;
  double startLfoMin = 0.0;
  double startLfoMax = 0.0;
  bool startLfoActive = false;
  double rate = 1.0;
  double rateLfoPeriod = 2.0;
  double rateLfoMin = 1.0;
  double rateLfoMax = 1.0;
  bool rateLfoActive = false;
};

struct EngineProps {
  std::optional<double> inDb;
  std::optional<double> dryDb;
  std::optional<double> wetDb;
  std::optional<double> inDbSlew;
  std::optional<double> dryDbSlew;
  std::optional<double> wetDbSlew;
  std::optional<double> rvPredelay;
  std::optional<double> rvPredelaySlew;
  std::optional<double> rvIn;
  std::optional<double> rvInSlew;
  std::optional<double> rvLpf;
  std::optional<double> rvLpfSlew;
  std::optional<double> rvHpf;
  std::optional<double> rvHpfSlew;
  std::optional<double> rvDamp;
  std::optional<double> rvDampSlew;
  std::optional<double> rvModFreq;
  std::optional<double> rvModFreqSlew;
  std::optional<double> rvModDepth;
  std::optional<double> rvModDepthSlew;
};

struct EngineState {
  double bpm = 120.0;
  double inDb = 0.0;
  double dryDb = 0.0;
  double wetDb = 0.0;
  double inDbSlew = 0.0;
  double dryDbSlew = 0.0;
  double wetDbSlew = 0.0;
  double rvPredelay = 0.0;
  double rvPredelaySlew = 0.0;
  double rvIn = 0.0;
  double rvInSlew = 0.0;
  double rvLpf = 0.0;
  double rvLpfSlew = 0.0;
  double rvHpf = 0.0;
  double rvHpfSlew = 0.0;
  double rvDamp = 0.0;
  double rvDampSlew = 0.0;
  double rvModFreq = 0.0;
  double rvModFreqSlew = 0.0;
  double rvModDepth = 0.0;
  double rvModDepthSlew = 0.0;
};

class RuntimeHostApi {
 public:
  virtual ~RuntimeHostApi() = default;

  virtual RuntimeHostResult<int> createLoop(const LoopSpec& spec) = 0;
  virtual RuntimeHostResult<int> duplicateLoop(int loopId) = 0;
  virtual RuntimeHostStatus deleteLoop(int loopId) = 0;
  virtual RuntimeHostStatus clearLoop(int loopId) = 0;
  virtual RuntimeHostResult<std::vector<int>> listLoops() = 0;
  virtual RuntimeHostStatus setLoop(int loopId, const LoopProps& props) = 0;
  virtual RuntimeHostResult<LoopState> getLoop(int loopId) = 0;
  virtual RuntimeHostStatus setLoopRecording(int loopId, bool on) = 0;
  virtual RuntimeHostStatus setLoopPlaying(int loopId, bool on) = 0;
  virtual RuntimeHostStatus jumpLoopSeconds(int loopId, double seconds) = 0;
  virtual RuntimeHostStatus jumpLoopNormalized(int loopId, double normalized) = 0;
  virtual RuntimeHostResult<double> setBpm(double bpm) = 0;
  virtual RuntimeHostResult<double> getBpm() const = 0;
  virtual RuntimeHostStatus setEngine(const EngineProps& props) = 0;
  virtual RuntimeHostResult<EngineState> getEngine() const = 0;
};

std::unique_ptr<RuntimeHostApi> makeDefaultRuntimeHostApi();
std::unique_ptr<RuntimeHostApi> makeEngineRuntimeHostApi();

}  // namespace lico
