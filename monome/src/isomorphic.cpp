#include "oooo/monome/grid_runtime.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <chrono>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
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

unsigned int tileIndex(unsigned int x, unsigned int y, int cols) {
  const unsigned int tilesX = static_cast<unsigned int>((cols + 7) / 8);
  const unsigned int tileX = x / 8;
  const unsigned int tileY = y / 8;
  return tileY * tilesX + tileX;
}

unsigned int cornerIndexInTile(unsigned int x, unsigned int y) {
  const unsigned int lx = x % 8;
  const unsigned int ly = y % 8;
  if (lx == 0 && ly == 0) {
    return 0u;
  }
  if (lx == 7 && ly == 0) {
    return 1u;
  }
  if (lx == 0 && ly == 7) {
    return 2u;
  }
  if (lx == 7 && ly == 7) {
    return 3u;
  }
  return 4u;
}

bool cornerPositionForTile(unsigned int tile, unsigned int corner, unsigned int tilesX, int cols,
                           int rows, unsigned int& x, unsigned int& y) {
  if (corner > 3u || tilesX == 0u) {
    return false;
  }

  const unsigned int tileX = tile % tilesX;
  const unsigned int tileY = tile / tilesX;
  x = tileX * 8u;
  y = tileY * 8u;

  if (corner == 1u || corner == 3u) {
    x += 7u;
  }
  if (corner == 2u || corner == 3u) {
    y += 7u;
  }

  return x < static_cast<unsigned int>(cols) && y < static_cast<unsigned int>(rows);
}

int floorDiv(int numerator, int denominator) {
  int q = numerator / denominator;
  const int r = numerator % denominator;
  if (r != 0 && ((r > 0) != (denominator > 0))) {
    --q;
  }
  return q;
}

int scaleStepToCmajorSemitoneOffset(int scaleSteps) {
  static constexpr int kScale[7] = {0, 2, 4, 5, 7, 9, 11};  // C major
  const int octave = floorDiv(scaleSteps, 7);
  const int degree = scaleSteps - (octave * 7);  // [0, 6]
  return (octave * 12) + kScale[degree];
}

int isomorphicPitch(unsigned int x, unsigned int y) {
  static constexpr int kAnchorMidi = 36;      // C2
  static constexpr int kAnchorColumn = 1;     // per 8x8 tile local column (column 2 in docs tile)
  static constexpr int kAnchorRow = 7;        // per 8x8 tile local row (row 8 in docs tile)
  static constexpr int kColumnScaleStep = 3;  // move right by three scale steps
  static constexpr int kRowScaleStep = 1;     // move up by one scale step

  const int localColumn = static_cast<int>(x % 8);
  const int localRow = static_cast<int>(y % 8);
  const int scaleSteps = (localColumn - kAnchorColumn) * kColumnScaleStep +
                         (kAnchorRow - localRow) * kRowScaleStep;
  return kAnchorMidi + scaleStepToCmajorSemitoneOffset(scaleSteps);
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

  struct RecordedEvent {
    unsigned int x = 0u;
    unsigned int y = 0u;
    bool pressed = false;
    double dtSeconds = 0.0;
  };

  struct PatternSlot {
    std::vector<RecordedEvent> events;
    std::vector<unsigned int> playbackHeldCounts;
    bool hasData = false;
    bool isPlaying = false;
    bool isRecording = false;
    std::size_t playIndex = 0;
    double timeToNextEventSeconds = 0.0;
    std::chrono::steady_clock::time_point recordPrevTime{};
  };

  struct PendingCornerRecord {
    bool active = false;
    bool requiresHeldCorner = false;
    unsigned int cornerX = 0u;
    unsigned int cornerY = 0u;
    unsigned int tile = 0u;
    unsigned int corner = 0u;
  };

  constexpr float kPulseLifetimeSeconds = 1.6f;
  constexpr float kPulseSpeedCellsPerSecond = 5.0f;
  constexpr float kPulseBandWidth = 0.65f;
  constexpr float kPulsePeakContribution = 5.0f;  // start at level 5 near origin
  constexpr float kRippleLevelCap = 6.0f;         // allow overlaps to brighten slightly
  constexpr double kMinPatternDelaySeconds = 0.001;
  constexpr double kRecordBlinkHz = 5.0;
  constexpr int kMaxPlaybackEventsPerFrame = 128;
  constexpr auto kFrameInterval = std::chrono::milliseconds(16);  // ~60 FPS
  std::vector<Pulse> pulses;

  const int cols = device.has_value() ? device->cols : 16;
  const int rows = device.has_value() ? device->rows : 16;
  const std::size_t cellCount = static_cast<std::size_t>(cols * rows);
  std::vector<unsigned int> lastFrameLevels(static_cast<std::size_t>(cols * rows), 999u);
  std::vector<unsigned int> currentFrameLevels(static_cast<std::size_t>(cols * rows), 0u);
  std::vector<bool> heldKeys(cellCount, false);
  std::vector<bool> physicalHeldKeys(cellCount, false);
  std::vector<unsigned int> playbackHeldCounts(cellCount, 0u);
  std::vector<float> accumulatedLevels(static_cast<std::size_t>(cols * rows), 0.0f);
  const unsigned int tilesX = static_cast<unsigned int>((cols + 7) / 8);
  const unsigned int tileCount =
      tilesX * static_cast<unsigned int>((rows + 7) / 8);
  std::vector<std::array<PatternSlot, 4>> tilePatterns(static_cast<std::size_t>(tileCount));
  for (auto& tileSlots : tilePatterns) {
    for (auto& slot : tileSlots) {
      slot.playbackHeldCounts.assign(cellCount, 0u);
    }
  }
  PendingCornerRecord pendingRecord;
  std::optional<std::pair<unsigned int, unsigned int>> activeRecordingSlot;

  const auto refreshHeldKey = [&heldKeys, &physicalHeldKeys, &playbackHeldCounts](
                                  std::size_t idx) {
    heldKeys[idx] = physicalHeldKeys[idx] || playbackHeldCounts[idx] > 0u;
  };

  const auto emitLiveEventNow = [&pulses, &physicalHeldKeys, cols, rows, &refreshHeldKey](
                                    unsigned int x, unsigned int y, bool pressed) {
    if (x >= static_cast<unsigned int>(cols) || y >= static_cast<unsigned int>(rows)) {
      return;
    }

    const std::size_t idx = static_cast<std::size_t>(y * cols + x);
    physicalHeldKeys[idx] = pressed;
    refreshHeldKey(idx);
    if (pressed) {
      pulses.push_back(Pulse{static_cast<float>(x), static_cast<float>(y), 0.0f});
    }
  };

  const auto emitPlaybackEventNow =
      [&pulses, cols, rows, &playbackHeldCounts, &refreshHeldKey](
          PatternSlot& slot, unsigned int x, unsigned int y, bool pressed) {
        if (x >= static_cast<unsigned int>(cols) || y >= static_cast<unsigned int>(rows)) {
          return;
        }

        const std::size_t idx = static_cast<std::size_t>(y * cols + x);
        if (pressed) {
          ++slot.playbackHeldCounts[idx];
          ++playbackHeldCounts[idx];
          pulses.push_back(Pulse{static_cast<float>(x), static_cast<float>(y), 0.0f});
        } else if (slot.playbackHeldCounts[idx] > 0u) {
          --slot.playbackHeldCounts[idx];
          if (playbackHeldCounts[idx] > 0u) {
            --playbackHeldCounts[idx];
          }
        }
        refreshHeldKey(idx);
      };

  const auto appendRecordedEvent = [](PatternSlot& slot, unsigned int x, unsigned int y,
                                      bool pressed) {
    const auto now = std::chrono::steady_clock::now();
    double dtSeconds = 0.0;
    if (!slot.events.empty()) {
      dtSeconds = std::chrono::duration<double>(now - slot.recordPrevTime).count();
      if (dtSeconds < 0.0) {
        dtSeconds = 0.0;
      }
    }
    slot.recordPrevTime = now;
    slot.events.push_back(RecordedEvent{x, y, pressed, dtSeconds});
  };

  const auto stopRecordingSlot = [&](PatternSlot& slot) {
    if (!slot.isRecording) {
      return;
    }

    slot.isRecording = false;
    slot.isPlaying = false;
    slot.playIndex = 0;
    slot.timeToNextEventSeconds = 0.0;

    if (slot.events.empty()) {
      slot.hasData = false;
      return;
    }

    const auto now = std::chrono::steady_clock::now();
    double loopWrapDelay = std::chrono::duration<double>(now - slot.recordPrevTime).count();
    if (loopWrapDelay < kMinPatternDelaySeconds) {
      loopWrapDelay = kMinPatternDelaySeconds;
    }
    slot.events.front().dtSeconds = loopWrapDelay;
    slot.hasData = true;
  };

  const auto stopPlaybackSlot = [&](PatternSlot& slot) {
    for (std::size_t idx = 0; idx < slot.playbackHeldCounts.size(); ++idx) {
      const unsigned int heldBySlot = slot.playbackHeldCounts[idx];
      if (heldBySlot == 0u) {
        continue;
      }

      slot.playbackHeldCounts[idx] = 0u;
      if (playbackHeldCounts[idx] >= heldBySlot) {
        playbackHeldCounts[idx] -= heldBySlot;
      } else {
        playbackHeldCounts[idx] = 0u;
      }
      refreshHeldKey(idx);
    }

    slot.isPlaying = false;
    slot.playIndex = 0;
    slot.timeToNextEventSeconds = 0.0;
  };

  const auto startPlaybackSlot = [&](PatternSlot& slot) {
    stopPlaybackSlot(slot);

    if (!slot.hasData || slot.events.empty()) {
      slot.isPlaying = false;
      return;
    }

    slot.isPlaying = true;
    slot.playIndex = 0;
    emitPlaybackEventNow(slot, slot.events[0].x, slot.events[0].y, slot.events[0].pressed);

    const std::size_t nextIndex = (slot.playIndex + 1) % slot.events.size();
    slot.timeToNextEventSeconds = slot.events[nextIndex].dtSeconds;
    if (slot.timeToNextEventSeconds < 0.0) {
      slot.timeToNextEventSeconds = 0.0;
    }
  };

  runtime.setKeyHandler([&](unsigned int x, unsigned int y, bool pressed) {
    if (x >= static_cast<unsigned int>(cols) || y >= static_cast<unsigned int>(rows)) {
      return;
    }

    const unsigned int grid = tileIndex(x, y, cols);
    const unsigned int corner = cornerIndexInTile(x, y);
    const bool isCorner = corner < 4u;
    const int pitch = isomorphicPitch(x, y);
    std::cout << (pressed ? "pressed" : "unpressed") << " (" << x << ", " << y
              << ") grid=" << grid << " pitch=" << pitch << std::endl;

    emitLiveEventNow(x, y, pressed);

    bool stoppedRecordingFromCornerPress = false;
    bool startedRecordingFromPending = false;

    if (isCorner && pressed && grid < tilePatterns.size()) {
      PatternSlot& slot = tilePatterns[grid][corner];
      if (slot.isRecording) {
        stopRecordingSlot(slot);
        if (activeRecordingSlot.has_value() && activeRecordingSlot->first == grid &&
            activeRecordingSlot->second == corner) {
          activeRecordingSlot.reset();
        }
        stoppedRecordingFromCornerPress = true;
      } else if (slot.hasData) {
        if (slot.isPlaying) {
          stopPlaybackSlot(slot);
        } else {
          startPlaybackSlot(slot);
        }

        pendingRecord.active = true;
        pendingRecord.requiresHeldCorner = true;
        pendingRecord.cornerX = x;
        pendingRecord.cornerY = y;
        pendingRecord.tile = grid;
        pendingRecord.corner = corner;
      } else {
        pendingRecord.active = true;
        pendingRecord.requiresHeldCorner = false;
        pendingRecord.cornerX = x;
        pendingRecord.cornerY = y;
        pendingRecord.tile = grid;
        pendingRecord.corner = corner;
      }
    }

    if (isCorner && !pressed && pendingRecord.active && pendingRecord.requiresHeldCorner &&
        pendingRecord.tile == grid && pendingRecord.corner == corner) {
      pendingRecord.active = false;
    }

    if (!isCorner && pressed && pendingRecord.active && pendingRecord.tile < tilePatterns.size() &&
        pendingRecord.corner < 4u) {
      bool canStartPendingRecording = true;
      if (pendingRecord.requiresHeldCorner) {
        const std::size_t cornerIdx =
            static_cast<std::size_t>(pendingRecord.cornerY * cols + pendingRecord.cornerX);
        if (cornerIdx >= physicalHeldKeys.size() || !physicalHeldKeys[cornerIdx]) {
          canStartPendingRecording = false;
          pendingRecord.active = false;
        }
      }

      if (canStartPendingRecording) {
        if (activeRecordingSlot.has_value()) {
          PatternSlot& active =
              tilePatterns[activeRecordingSlot->first][activeRecordingSlot->second];
          stopRecordingSlot(active);
        }

        PatternSlot& slot = tilePatterns[pendingRecord.tile][pendingRecord.corner];
        stopPlaybackSlot(slot);
        slot.events.clear();
        slot.hasData = false;
        slot.isRecording = true;
        slot.playIndex = 0;
        slot.timeToNextEventSeconds = 0.0;
        slot.recordPrevTime = std::chrono::steady_clock::now();

        activeRecordingSlot = std::make_pair(pendingRecord.tile, pendingRecord.corner);
        appendRecordedEvent(slot, x, y, pressed);
        startedRecordingFromPending = true;
        pendingRecord.active = false;
      }
    }

    if (activeRecordingSlot.has_value()) {
      PatternSlot& slot = tilePatterns[activeRecordingSlot->first][activeRecordingSlot->second];
      if (slot.isRecording && !startedRecordingFromPending && !stoppedRecordingFromCornerPress) {
        appendRecordedEvent(slot, x, y, pressed);
      }
    }
  });

  std::cout << "Press grid keys to emit isomorphic ripples. Ctrl+C to quit." << std::endl;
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

    if (!runtime.poll(0)) {
      std::cerr << "Device event loop stopped (disconnect or error)." << std::endl;
      return EXIT_FAILURE;
    }

    const float dt = std::chrono::duration<float>(now - lastTick).count();
    lastTick = now;

    for (auto& tileSlots : tilePatterns) {
      for (auto& slot : tileSlots) {
        if (!slot.isPlaying) {
          continue;
        }

        if (!slot.hasData || slot.events.empty()) {
          stopPlaybackSlot(slot);
          continue;
        }

        slot.timeToNextEventSeconds -= static_cast<double>(dt);
        int eventsProcessed = 0;
        while (slot.timeToNextEventSeconds <= 0.0 && eventsProcessed < kMaxPlaybackEventsPerFrame) {
          slot.playIndex = (slot.playIndex + 1) % slot.events.size();
          const auto& event = slot.events[slot.playIndex];
          emitPlaybackEventNow(slot, event.x, event.y, event.pressed);

          const std::size_t nextIndex = (slot.playIndex + 1) % slot.events.size();
          slot.timeToNextEventSeconds += std::max(0.0, slot.events[nextIndex].dtSeconds);
          ++eventsProcessed;
        }

        if (slot.timeToNextEventSeconds <= 0.0) {
          slot.timeToNextEventSeconds = kMinPatternDelaySeconds;
        }
      }
    }

    for (auto& pulse : pulses) {
      pulse.ageSeconds += dt;
    }
    const float pulseLifetimeSeconds = kPulseLifetimeSeconds;
    pulses.erase(std::remove_if(pulses.begin(), pulses.end(),
                                [pulseLifetimeSeconds](const Pulse& pulse) {
                                  return pulse.ageSeconds > pulseLifetimeSeconds;
                                }),
                 pulses.end());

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

    const double nowSeconds = std::chrono::duration<double>(now.time_since_epoch()).count();
    const double blinkPhase = std::fmod(nowSeconds * kRecordBlinkHz, 1.0);
    const bool blinkOn = blinkPhase < 0.5;
    for (unsigned int tile = 0u; tile < tileCount; ++tile) {
      for (unsigned int corner = 0u; corner < 4u; ++corner) {
        const PatternSlot& slot = tilePatterns[tile][corner];
        if (!slot.isRecording && !slot.isPlaying) {
          continue;
        }

        unsigned int cx = 0u;
        unsigned int cy = 0u;
        if (!cornerPositionForTile(tile, corner, tilesX, cols, rows, cx, cy)) {
          continue;
        }

        const std::size_t idx = static_cast<std::size_t>(cy * cols + cx);
        if (slot.isRecording) {
          currentFrameLevels[idx] = blinkOn ? 15u : 0u;
        } else if (slot.isPlaying) {
          currentFrameLevels[idx] = 15u;
        }
      }
    }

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
