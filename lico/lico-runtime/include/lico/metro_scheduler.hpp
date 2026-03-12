#pragma once

#include <chrono>
#include <functional>
#include <mutex>
#include <unordered_map>

namespace lico {

class MetroScheduler {
 public:
  struct Metro {
    bool active = false;
    double seconds = 1.0;
    int count = 0;  // <=0 is infinite
    int stage = 0;
    std::chrono::steady_clock::time_point nextTick;
  };

  void start(int indexZeroBased, double seconds, int count, int stage);
  void stop(int indexZeroBased);
  void clear();

  void poll(const std::function<void(int indexZeroBased, int stageZeroBased)>& callback);

 private:
  std::mutex mutex_;
  std::unordered_map<int, Metro> metros_;
};

}  // namespace lico
