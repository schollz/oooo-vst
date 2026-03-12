#pragma once

#include <functional>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

struct monome;
struct monome_event;

namespace oooo::monome {

struct GridDeviceInfo {
  std::string devicePath;
  std::string serial;
  std::string friendlyName;
  std::string protocol;
  int rows = 0;
  int cols = 0;
};

class GridRuntime {
 public:
  using KeyHandler = std::function<void(unsigned int x, unsigned int y, bool pressed)>;

  GridRuntime();
  ~GridRuntime();

  GridRuntime(const GridRuntime&) = delete;
  GridRuntime& operator=(const GridRuntime&) = delete;

  static std::vector<GridDeviceInfo> enumerateDevices();

  bool connect(const std::string& devicePath);
  bool connectFirstAvailable();
  void disconnect();

  bool isConnected() const;
  const std::optional<GridDeviceInfo>& connectedDevice() const;

  bool led(unsigned int x, unsigned int y, unsigned int val);
  bool ledLevel(unsigned int x, unsigned int y, unsigned int level);
  bool ledLevelMap8x8(unsigned int xOff, unsigned int yOff, const uint8_t* data64);
  bool clear();

  void setKeyHandler(KeyHandler handler);

  // Poll and dispatch pending input events. timeoutMs < 0 blocks indefinitely.
  bool poll(int timeoutMs);

 private:
  static void handleButtonDown(const ::monome_event* event, void* userData);
  static void handleButtonUp(const ::monome_event* event, void* userData);

  bool registerHandlers();
  void dispatchKey(unsigned int x, unsigned int y, bool pressed);

  ::monome* handle_;
  std::optional<GridDeviceInfo> connectedDevice_;
  KeyHandler keyHandler_;
};

}  // namespace oooo::monome
