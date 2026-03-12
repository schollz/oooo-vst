#include "oooo/monome/grid_runtime.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <chrono>
#include <iostream>
#include <string>
#include <vector>

namespace {
volatile std::sig_atomic_t gShouldStop = 0;

void handleSignal(int) { gShouldStop = 1; }

void printDevices(const std::vector<oooo::monome::GridDeviceInfo>& devices) {
  if (devices.empty()) {
    std::cout << "No monome devices detected." << std::endl;
    return;
  }

  std::cout << "Detected monome devices:" << std::endl;
  for (std::size_t i = 0; i < devices.size(); ++i) {
    const auto& d = devices[i];
    std::cout << "  [" << i << "] " << d.devicePath << " | " << d.cols << "x" << d.rows;
    if (!d.friendlyName.empty()) {
      std::cout << " | " << d.friendlyName;
    }
    if (!d.serial.empty()) {
      std::cout << " | serial=" << d.serial;
    }
    std::cout << std::endl;
  }
}

}  // namespace

int main(int argc, char** argv) {
  std::signal(SIGINT, handleSignal);
  std::signal(SIGTERM, handleSignal);

  oooo::monome::GridRuntime runtime;

  bool connected = false;
  if (argc > 1) {
    connected = runtime.connect(argv[1]);
    if (!connected) {
      std::cerr << "Failed to connect to requested device: " << argv[1] << std::endl;
      return EXIT_FAILURE;
    }
  } else {
    connected = runtime.connectFirstAvailable();
    if (!connected) {
      const std::vector<oooo::monome::GridDeviceInfo> devices =
          oooo::monome::GridRuntime::enumerateDevices();
      printDevices(devices);
      std::cerr << "Unable to connect: no compatible monome device found." << std::endl;
      return EXIT_FAILURE;
    }
  }

  const auto& device = runtime.connectedDevice();
  if (device.has_value()) {
    std::cout << "Connected to " << device->devicePath << " (" << device->cols << "x" << device->rows
              << ")" << std::endl;
  }

  struct Pulse {
    float x = 0.0f;
    float y = 0.0f;
    float ageSeconds = 0.0f;
  };

  constexpr float kPulseLifetimeSeconds = 1.6f;
  constexpr float kPulseSpeedCellsPerSecond = 5.0f;
  constexpr float kPulseBandWidth = 0.65f;
  constexpr float kPulsePeakContribution = 5.0f;  // start at level 5 near origin
  constexpr float kRippleLevelCap = 6.0f;         // allow overlaps to brighten slightly
  constexpr auto kFrameInterval = std::chrono::milliseconds(16);  // ~60 FPS
  std::vector<Pulse> pulses;

  const int cols = device.has_value() ? device->cols : 16;
  const int rows = device.has_value() ? device->rows : 16;
  std::vector<unsigned int> lastFrameLevels(static_cast<std::size_t>(cols * rows), 999u);
  std::vector<unsigned int> currentFrameLevels(static_cast<std::size_t>(cols * rows), 0u);
  std::vector<bool> heldKeys(static_cast<std::size_t>(cols * rows), false);
  std::vector<float> accumulatedLevels(static_cast<std::size_t>(cols * rows), 0.0f);

  runtime.setKeyHandler([&pulses, &heldKeys, cols, rows](unsigned int x, unsigned int y, bool pressed) {
    std::cout << (pressed ? "pressed" : "unpressed") << " (" << x << ", " << y << ")"
              << std::endl;
    if (x < static_cast<unsigned int>(cols) && y < static_cast<unsigned int>(rows)) {
      const std::size_t idx = static_cast<std::size_t>(y * cols + x);
      heldKeys[idx] = pressed;
    }
    if (pressed) {
      pulses.push_back(Pulse{static_cast<float>(x), static_cast<float>(y), 0.0f});
    }
  });

  std::cout << "Press grid keys to emit fading low-intensity ripples. Ctrl+C to quit." << std::endl;
  auto lastTick = std::chrono::steady_clock::now();
  auto nextFrame = lastTick + kFrameInterval;
  while (!gShouldStop) {
    const auto nowForWait = std::chrono::steady_clock::now();
    int waitMs = 0;
    if (nowForWait < nextFrame) {
      waitMs = static_cast<int>(
          std::chrono::duration_cast<std::chrono::milliseconds>(nextFrame - nowForWait).count());
    }

    if (!runtime.poll(waitMs)) {
      std::cerr << "Device event loop stopped (disconnect or error)." << std::endl;
      return EXIT_FAILURE;
    }

    const auto now = std::chrono::steady_clock::now();
    if (now < nextFrame) {
      continue;
    }

    // Drain any events that arrived just before the frame boundary.
    if (!runtime.poll(0)) {
      std::cerr << "Device event loop stopped (disconnect or error)." << std::endl;
      return EXIT_FAILURE;
    }

    const float dt = std::chrono::duration<float>(now - lastTick).count();
    lastTick = now;

    for (auto& pulse : pulses) {
      pulse.ageSeconds += dt;
    }
    const float pulseLifetimeSeconds = kPulseLifetimeSeconds;
    pulses.erase(std::remove_if(pulses.begin(), pulses.end(),
                                [pulseLifetimeSeconds](const Pulse& pulse) {
                                  return pulse.ageSeconds > pulseLifetimeSeconds;
                                }),
                 pulses.end());

    // Accumulate all ripple contributions into a frame matrix so overlapping
    // pulses add together deterministically before quantization/output.
    std::fill(accumulatedLevels.begin(), accumulatedLevels.end(), 0.0f);
    for (const auto& pulse : pulses) {
      for (int y = 0; y < rows; ++y) {
        for (int x = 0; x < cols; ++x) {
          const float dx = static_cast<float>(x) - pulse.x;
          const float dy = static_cast<float>(y) - pulse.y;
          const float distance = std::sqrt(dx * dx + dy * dy);
          const float ringRadius = pulse.ageSeconds * kPulseSpeedCellsPerSecond;
          const float spread = (distance - ringRadius) / kPulseBandWidth;
          const float ring = std::exp(-(spread * spread));
          const float envelope = std::max(0.0f, 1.0f - (pulse.ageSeconds / kPulseLifetimeSeconds));
          const std::size_t idx = static_cast<std::size_t>(y * cols + x);
          accumulatedLevels[idx] += kPulsePeakContribution * ring * envelope * envelope;
        }
      }
    }

    for (int y = 0; y < rows; ++y) {
      for (int x = 0; x < cols; ++x) {
        const std::size_t idx = static_cast<std::size_t>(y * cols + x);
        const float cappedLevel = std::min(accumulatedLevels[idx], kRippleLevelCap);
        const unsigned int quantizedLevel =
            static_cast<unsigned int>(std::clamp(std::lround(cappedLevel), 0l, 6l));
        currentFrameLevels[idx] = heldKeys[idx] ? 15u : quantizedLevel;
      }
    }

    // Push only dirty 8x8 tiles. This is the key optimization that keeps
    // animation speed stable when many presses/ripples are active.
    for (int yOff = 0; yOff < rows; yOff += 8) {
      for (int xOff = 0; xOff < cols; xOff += 8) {
        bool dirty = false;
        for (int yy = 0; yy < 8 && !dirty; ++yy) {
          const int y = yOff + yy;
          if (y >= rows) {
            break;
          }
          for (int xx = 0; xx < 8; ++xx) {
            const int x = xOff + xx;
            if (x >= cols) {
              break;
            }
            const std::size_t idx = static_cast<std::size_t>(y * cols + x);
            if (currentFrameLevels[idx] != lastFrameLevels[idx]) {
              dirty = true;
              break;
            }
          }
        }

        if (!dirty) {
          continue;
        }

        std::array<uint8_t, 64> tile{};
        for (int yy = 0; yy < 8; ++yy) {
          const int y = yOff + yy;
          for (int xx = 0; xx < 8; ++xx) {
            const int x = xOff + xx;
            uint8_t v = 0;
            if (x < cols && y < rows) {
              const std::size_t idx = static_cast<std::size_t>(y * cols + x);
              v = static_cast<uint8_t>(currentFrameLevels[idx]);
            }
            tile[static_cast<std::size_t>(yy * 8 + xx)] = v;
          }
        }

        if (runtime.ledLevelMap8x8(static_cast<unsigned int>(xOff), static_cast<unsigned int>(yOff),
                                   tile.data())) {
          for (int yy = 0; yy < 8; ++yy) {
            const int y = yOff + yy;
            if (y >= rows) {
              break;
            }
            for (int xx = 0; xx < 8; ++xx) {
              const int x = xOff + xx;
              if (x >= cols) {
                break;
              }
              const std::size_t idx = static_cast<std::size_t>(y * cols + x);
              lastFrameLevels[idx] = currentFrameLevels[idx];
            }
          }
        }
      }
    }

    nextFrame += kFrameInterval;
    if (now > (nextFrame + (kFrameInterval * 4))) {
      nextFrame = now + kFrameInterval;
    }
  }

  runtime.clear();
  runtime.disconnect();
  std::cout << "Exited." << std::endl;
  return EXIT_SUCCESS;
}
