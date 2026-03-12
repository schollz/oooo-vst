#include "lico/clock_scheduler.hpp"

#include <cmath>
#include <vector>

namespace lico {

ClockScheduler::ClockScheduler()
    : startTime_(std::chrono::steady_clock::now()), bpm_(120.0), running_(true), source_(0) {}

void ClockScheduler::scheduleSleep(int coroId, double seconds) {
  if (seconds < 0) {
    seconds = 0;
  }
  std::lock_guard<std::mutex> lock(mutex_);
  Event ev;
  ev.mode = Mode::Sleep;
  ev.active = true;
  ev.wakeTime = std::chrono::steady_clock::now() + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                                   std::chrono::duration<double>(seconds));
  events_[coroId] = ev;
}

void ClockScheduler::scheduleSync(int coroId, double syncBeat, double syncOffset) {
  if (syncBeat <= 0) {
    return;
  }
  std::lock_guard<std::mutex> lock(mutex_);
  auto now = std::chrono::steady_clock::now();
  double currentBeat = nowBeatsUnsafe(now);

  Event ev;
  ev.mode = Mode::Sync;
  ev.active = true;
  ev.syncBeat = syncBeat;
  ev.syncOffset = syncOffset;

  auto it = events_.find(coroId);
  if (it != events_.end() && it->second.active && it->second.mode == Mode::Sync) {
    ev.wakeBeat = nextSyncBeat(it->second.wakeBeat, syncBeat, syncOffset);
  } else {
    ev.wakeBeat = nextSyncBeat(currentBeat, syncBeat, syncOffset);
  }
  events_[coroId] = ev;
}

void ClockScheduler::cancel(int coroId) {
  std::lock_guard<std::mutex> lock(mutex_);
  events_.erase(coroId);
}

void ClockScheduler::clear() {
  std::lock_guard<std::mutex> lock(mutex_);
  events_.clear();
}

void ClockScheduler::setTempo(double bpm) {
  if (bpm <= 0) {
    return;
  }

  std::lock_guard<std::mutex> lock(mutex_);
  auto now = std::chrono::steady_clock::now();
  double beatNow = nowBeatsUnsafe(now);
  startTime_ = now - std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                         std::chrono::duration<double>(beatNow * 60.0 / bpm));
  bpm_ = bpm;

  for (auto& [id, ev] : events_) {
    (void)id;
    if (ev.active && ev.mode == Mode::Sync) {
      ev.wakeBeat = nextSyncBeat(beatNow, ev.syncBeat, ev.syncOffset);
    }
  }
}

double ClockScheduler::getTempo() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return bpm_;
}

double ClockScheduler::getBeats() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return nowBeatsUnsafe(std::chrono::steady_clock::now());
}

double ClockScheduler::getBeatSec() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return 60.0 / bpm_;
}

void ClockScheduler::startInternal() {
  std::lock_guard<std::mutex> lock(mutex_);
  startTime_ = std::chrono::steady_clock::now();
  running_ = true;
}

void ClockScheduler::stopInternal() {
  std::lock_guard<std::mutex> lock(mutex_);
  running_ = false;
}

bool ClockScheduler::isRunning() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return running_;
}

void ClockScheduler::setSourceInternal() {
  std::lock_guard<std::mutex> lock(mutex_);
  source_ = 0;
}

bool ClockScheduler::setSourceMidi() {
  std::lock_guard<std::mutex> lock(mutex_);
  source_ = 1;
  return false;
}

void ClockScheduler::poll(const std::function<void(int coroId, double value)>& callback) {
  std::vector<std::pair<int, double>> due;

  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto now = std::chrono::steady_clock::now();
    double beatsNow = nowBeatsUnsafe(now);

    for (auto& [coroId, ev] : events_) {
      if (!ev.active) {
        continue;
      }

      if (ev.mode == Mode::Sleep) {
        if (now >= ev.wakeTime) {
          ev.active = false;
          due.emplace_back(coroId, std::chrono::duration<double>(now.time_since_epoch()).count());
        }
      } else {
        if (beatsNow >= ev.wakeBeat) {
          ev.active = false;
          due.emplace_back(coroId, beatsNow);
        }
      }
    }

    for (auto it = events_.begin(); it != events_.end();) {
      if (!it->second.active) {
        it = events_.erase(it);
      } else {
        ++it;
      }
    }
  }

  for (const auto& [id, value] : due) {
    callback(id, value);
  }
}

double ClockScheduler::nowBeatsUnsafe(std::chrono::steady_clock::time_point now) const {
  if (!running_) {
    return 0.0;
  }
  return std::chrono::duration<double>(now - startTime_).count() * (bpm_ / 60.0);
}

double ClockScheduler::nextSyncBeat(double current, double quantum, double offset) const {
  if (quantum <= 0) {
    return current;
  }

  double next = std::ceil((current + 1e-9) / quantum) * quantum;
  next += offset;
  while (next < current + 1e-9) {
    next += quantum;
  }
  if (next < 0) {
    next = 0;
  }
  return next;
}

}  // namespace lico
