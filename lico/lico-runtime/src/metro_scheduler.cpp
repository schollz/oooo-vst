#include "lico/metro_scheduler.hpp"

#include <vector>

namespace lico {

void MetroScheduler::start(int indexZeroBased, double seconds, int count, int stage) {
  if (seconds <= 0) {
    return;
  }
  std::lock_guard<std::mutex> lock(mutex_);
  Metro metro;
  metro.active = true;
  metro.seconds = seconds;
  metro.count = count;
  metro.stage = stage > 0 ? stage : 0;
  metro.nextTick = std::chrono::steady_clock::now() + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                                   std::chrono::duration<double>(seconds));
  metros_[indexZeroBased] = metro;
}

void MetroScheduler::stop(int indexZeroBased) {
  std::lock_guard<std::mutex> lock(mutex_);
  metros_.erase(indexZeroBased);
}

void MetroScheduler::clear() {
  std::lock_guard<std::mutex> lock(mutex_);
  metros_.clear();
}

void MetroScheduler::poll(
    const std::function<void(int indexZeroBased, int stageZeroBased)>& callback) {
  std::vector<std::pair<int, int>> due;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto now = std::chrono::steady_clock::now();
    for (auto it = metros_.begin(); it != metros_.end();) {
      auto& metro = it->second;
      while (metro.active && now >= metro.nextTick) {
        due.emplace_back(it->first, metro.stage);
        metro.stage += 1;

        if (metro.count > 0 && metro.stage >= metro.count) {
          metro.active = false;
          break;
        }

        metro.nextTick += std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(metro.seconds));
      }

      if (!metro.active) {
        it = metros_.erase(it);
      } else {
        ++it;
      }
    }
  }

  for (const auto& [index, stage] : due) {
    callback(index, stage);
  }
}

}  // namespace lico
