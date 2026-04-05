#include "oooo/monome/grid_runtime.hpp"

#if !defined(_WIN32)
#include <poll.h>
#else
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <setupapi.h>
#endif

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

extern "C" {
#include <monome.h>
}

namespace oooo::monome {
namespace {

std::vector<std::string> listCandidateDevices() {
#if defined(_WIN32)
  // Match libmonome's Windows backend: enumerate present COM ports.
  static constexpr GUID kGuidDevInterfaceComport = {
      0x86e0d1e0L, 0x8089, 0x11d0, {0x9c, 0xe4, 0x08, 0x00, 0x3e, 0x30, 0x1f, 0x73}};

  auto getPortName = [](HDEVINFO devInfo, SP_DEVINFO_DATA* devData) -> std::optional<std::string> {
    HKEY key =
        SetupDiOpenDevRegKey(devInfo, devData, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
    if (key == INVALID_HANDLE_VALUE) {
      return std::nullopt;
    }

    std::array<char, 256> valueBuf {};
    DWORD valueType = REG_SZ;
    DWORD valueSize = static_cast<DWORD>(valueBuf.size());
    const auto status = RegQueryValueExA(key,
                                         "PortName",
                                         nullptr,
                                         &valueType,
                                         reinterpret_cast<LPBYTE>(valueBuf.data()),
                                         &valueSize);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS || valueType != REG_SZ || valueSize == 0) {
      return std::nullopt;
    }

    valueBuf[valueBuf.size() - 1] = '\0';
    std::string portName(valueBuf.data());
    if (portName.empty()) {
      return std::nullopt;
    }

    return portName;
  };

  std::vector<std::string> paths;
  HDEVINFO devInfo =
      SetupDiGetClassDevsA(&kGuidDevInterfaceComport, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
  if (devInfo == INVALID_HANDLE_VALUE) {
    return paths;
  }

  SP_DEVINFO_DATA devData {};
  devData.cbSize = sizeof(devData);

  for (DWORD index = 0; SetupDiEnumDeviceInfo(devInfo, index, &devData); ++index) {
    auto portName = getPortName(devInfo, &devData);
    if (!portName.has_value()) {
      continue;
    }
    paths.push_back(std::move(*portName));
  }

  SetupDiDestroyDeviceInfoList(devInfo);
  std::sort(paths.begin(), paths.end());
  paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
  return paths;
#else
  static constexpr const char* kPrefixes[] = {
      "ttyACM", "ttyUSB", "tty.usb", "cu.usb", "cu.usbmodem", "cu.usbserial"};

  std::vector<std::string> paths;
  std::error_code ec;
  for (const auto& entry : std::filesystem::directory_iterator("/dev", ec)) {
    if (ec || !entry.is_character_file(ec)) {
      continue;
    }

    const std::string filename = entry.path().filename().string();
    const bool isCandidate = std::any_of(std::begin(kPrefixes), std::end(kPrefixes),
                                         [&filename](const char* prefix) {
                                           return filename.rfind(prefix, 0) == 0;
                                         });
    if (isCandidate) {
      paths.push_back(entry.path().string());
    }
  }

  std::sort(paths.begin(), paths.end());
  return paths;
#endif
}

std::optional<GridDeviceInfo> probeDevice(const std::string& devicePath) {
  monome_t* handle = monome_open(devicePath.c_str());
  if (handle == nullptr) {
    return std::nullopt;
  }

  GridDeviceInfo info;
  info.devicePath = devicePath;
  if (const char* serial = monome_get_serial(handle); serial != nullptr) {
    info.serial = serial;
  }
  if (const char* friendlyName = monome_get_friendly_name(handle); friendlyName != nullptr) {
    info.friendlyName = friendlyName;
  }
  if (const char* protocol = monome_get_proto(handle); protocol != nullptr) {
    info.protocol = protocol;
  }
  info.rows = monome_get_rows(handle);
  info.cols = monome_get_cols(handle);

  monome_close(handle);
  return info;
}

}  // namespace

GridRuntime::GridRuntime() : handle_(nullptr) {}

GridRuntime::~GridRuntime() { disconnect(); }

std::vector<GridDeviceInfo> GridRuntime::enumerateDevices() {
  const std::vector<std::string> candidates = listCandidateDevices();
  std::vector<GridDeviceInfo> devices;
  devices.reserve(candidates.size());

  std::set<std::string> seenSerials;
  for (const std::string& path : candidates) {
    std::optional<GridDeviceInfo> info = probeDevice(path);
    if (!info.has_value()) {
      continue;
    }

    if (!info->serial.empty()) {
      if (!seenSerials.insert(info->serial).second) {
        continue;
      }
    }

    devices.push_back(std::move(*info));
  }

  return devices;
}

bool GridRuntime::connect(const std::string& devicePath) {
  disconnect();

  monome_t* handle = nullptr;
  for (int attempt = 0; attempt < 6; ++attempt) {
    handle = monome_open(devicePath.c_str());
    if (handle != nullptr) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }

  if (handle == nullptr) {
    return false;
  }

  GridDeviceInfo info;
  info.devicePath = devicePath;
  if (const char* serial = monome_get_serial(handle); serial != nullptr) {
    info.serial = serial;
  }
  if (const char* friendlyName = monome_get_friendly_name(handle); friendlyName != nullptr) {
    info.friendlyName = friendlyName;
  }
  if (const char* protocol = monome_get_proto(handle); protocol != nullptr) {
    info.protocol = protocol;
  }
  info.rows = monome_get_rows(handle);
  info.cols = monome_get_cols(handle);

  handle_ = handle;
  connectedDevice_ = std::move(info);

  if (!registerHandlers()) {
    disconnect();
    return false;
  }

  // Some devices may transiently reject LED commands right after open.
  // Keep the connection alive and treat clear as best-effort.
  clear();
  return true;
}

bool GridRuntime::connectFirstAvailable() {
  const std::vector<std::string> candidates = listCandidateDevices();
  for (const std::string& path : candidates) {
    if (connect(path)) {
      return true;
    }
  }
  return false;
}

void GridRuntime::disconnect() {
  if (handle_ != nullptr) {
    monome_close(handle_);
    handle_ = nullptr;
  }
  connectedDevice_.reset();
}

bool GridRuntime::isConnected() const { return handle_ != nullptr; }

const std::optional<GridDeviceInfo>& GridRuntime::connectedDevice() const {
  return connectedDevice_;
}

bool GridRuntime::led(unsigned int x, unsigned int y, unsigned int val) {
  if (handle_ == nullptr) {
    return false;
  }
  return monome_led_set(handle_, x, y, val ? 1u : 0u) == 0;
}

bool GridRuntime::ledLevel(unsigned int x, unsigned int y, unsigned int level) {
  if (handle_ == nullptr) {
    return false;
  }

  const unsigned int clampedLevel = std::min(level, 15u);
  // Keep this single-shot and non-blocking. Frame producers should batch writes;
  // per-cell retries here can cause visible slowdowns under multi-press load.
  return monome_led_level_set(handle_, x, y, clampedLevel) == 0;
}

bool GridRuntime::ledLevelMap8x8(unsigned int xOff, unsigned int yOff, const uint8_t* data64) {
  if (handle_ == nullptr || data64 == nullptr) {
    return false;
  }
  // Preferred throughput path: one command updates an entire 8x8 tile.
  return monome_led_level_map(handle_, xOff, yOff, data64) == 0;
}

bool GridRuntime::clear() {
  if (handle_ == nullptr) {
    return false;
  }
  if (monome_led_level_all(handle_, 0) == 0) {
    return true;
  }
  return monome_led_all(handle_, 0) == 0;
}

void GridRuntime::setKeyHandler(KeyHandler handler) { keyHandler_ = std::move(handler); }

bool GridRuntime::poll(int timeoutMs) {
  if (handle_ == nullptr) {
    return false;
  }

#if defined(_WIN32)
  const auto start = std::chrono::steady_clock::now();
  while (true) {
    const int handled = monome_event_handle_next(handle_);
    if (handled < 0) {
      return false;
    }
    if (handled > 0) {
      // Drain immediately available events so callers can render once per tick.
      while (true) {
        const int more = monome_event_handle_next(handle_);
        if (more < 0) {
          return false;
        }
        if (more == 0) {
          break;
        }
      }
      return true;
    }

    if (timeoutMs == 0) {
      return true;
    }
    if (timeoutMs > 0) {
      const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now() - start);
      if (elapsed.count() >= timeoutMs) {
        return true;
      }
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
#else
  const int fd = monome_get_fd(handle_);
  if (fd < 0) {
    return false;
  }
  constexpr short kPollFatalBits = static_cast<short>(POLLERR | POLLHUP | POLLNVAL);

  pollfd pfd;
  pfd.fd = fd;
  pfd.events = POLLIN;
  pfd.revents = 0;

  const int pollResult = ::poll(&pfd, 1, timeoutMs);
  if (pollResult < 0) {
    return errno == EINTR || errno == EAGAIN;
  }
  if (pollResult == 0) {
    return true;
  }

  const bool hasInput = (pfd.revents & POLLIN) != 0;
  if ((pfd.revents & kPollFatalBits) != 0 && !hasInput) {
    return false;
  }
  if (!hasInput) {
    return true;
  }

  const int handled = monome_event_handle_next(handle_);
  if (handled < 0) {
    return false;
  }

  // Coalesce bursts of key events so callers can render once per frame.
  // This avoids event-rate-coupled rendering stalls when many keys are pressed.
  while (true) {
    pollfd pending;
    pending.fd = fd;
    pending.events = POLLIN;
    pending.revents = 0;

    const int pendingResult = ::poll(&pending, 1, 0);
    if (pendingResult < 0) {
      return errno == EINTR || errno == EAGAIN;
    }
    if (pendingResult == 0) {
      break;
    }
    const bool pendingHasInput = (pending.revents & POLLIN) != 0;
    if ((pending.revents & kPollFatalBits) != 0 && !pendingHasInput) {
      return false;
    }
    if (!pendingHasInput) {
      break;
    }

    if (monome_event_handle_next(handle_) < 0) {
      return false;
    }
  }

  return true;
#endif
}

void GridRuntime::handleButtonDown(const monome_event_t* event, void* userData) {
  auto* self = static_cast<GridRuntime*>(userData);
  self->dispatchKey(event->grid.x, event->grid.y, true);
}

void GridRuntime::handleButtonUp(const monome_event_t* event, void* userData) {
  auto* self = static_cast<GridRuntime*>(userData);
  self->dispatchKey(event->grid.x, event->grid.y, false);
}

bool GridRuntime::registerHandlers() {
  if (handle_ == nullptr) {
    return false;
  }

  if (monome_register_handler(handle_, MONOME_BUTTON_DOWN, &GridRuntime::handleButtonDown, this) !=
      0) {
    return false;
  }

  if (monome_register_handler(handle_, MONOME_BUTTON_UP, &GridRuntime::handleButtonUp, this) != 0) {
    monome_unregister_handler(handle_, MONOME_BUTTON_DOWN);
    return false;
  }

  return true;
}

void GridRuntime::dispatchKey(unsigned int x, unsigned int y, bool pressed) {
  if (keyHandler_) {
    keyHandler_(x, y, pressed);
  }
}

}  // namespace oooo::monome
