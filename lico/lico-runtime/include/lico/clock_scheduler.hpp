#pragma once

#include <chrono>
#include <functional>
#include <mutex>
#include <optional>
#include <unordered_map>

namespace lico {

class ClockScheduler {
 public:
  enum class Mode { Sleep, Sync };

  struct Event {
    Mode mode = Mode::Sleep;
    double syncBeat = 0.0;
    double syncOffset = 0.0;
    std::chrono::steady_clock::time_point wakeTime;
    double wakeBeat = 0.0;
    bool active = false;
  };

  ClockScheduler();

  void scheduleSleep(int coroId, double seconds);
  void scheduleSync(int coroId, double syncBeat, double syncOffset);
  void cancel(int coroId);
  void clear();

  void setTempo(double bpm);
  double getTempo() const;
  double getBeats() const;
  double getBeatSec() const;

  void startInternal();
  void stopInternal();
  bool isRunning() const;

  void setSourceInternal();
  bool setSourceMidi();

  void poll(const std::function<void(int coroId, double value)>& callback);

 private:
  double nowBeatsUnsafe(std::chrono::steady_clock::time_point now) const;
  double nextSyncBeat(double current, double quantum, double offset) const;

  mutable std::mutex mutex_;
  std::unordered_map<int, Event> events_;
  std::chrono::steady_clock::time_point startTime_;
  double bpm_;
  bool running_;
  int source_;  // 0 internal, 1 midi
};

}  // namespace lico
