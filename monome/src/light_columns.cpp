#include "oooo/monome/grid_runtime.hpp"

#include <algorithm>
#include <csignal>
#include <cstdlib>
#include <iostream>

namespace {
volatile std::sig_atomic_t gShouldStop = 0;

void handleSignal(int) { gShouldStop = 1; }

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
      std::cerr << "Unable to connect: no compatible monome device found." << std::endl;
      return EXIT_FAILURE;
    }
  }

  const auto& device = runtime.connectedDevice();
  const int cols = device.has_value() ? device->cols : 16;
  const int activeCols = std::min(cols, 16);

  if (device.has_value()) {
    std::cout << "Connected to " << device->devicePath << " (" << device->cols << "x" << device->rows
              << ")" << std::endl;
  }

  std::cout << "Setting first row gradient (x=0..15 -> level=0..15). Ctrl+C to quit." << std::endl;

  runtime.clear();
  for (int x = 0; x < activeCols; ++x) {
    runtime.ledLevel(static_cast<unsigned int>(x), 0u, static_cast<unsigned int>(x));
  }

  while (!gShouldStop) {
    if (!runtime.poll(1000)) {
      std::cerr << "Device event loop stopped (disconnect or error)." << std::endl;
      return EXIT_FAILURE;
    }
  }

  runtime.clear();
  runtime.disconnect();
  std::cout << "Exited." << std::endl;
  return EXIT_SUCCESS;
}
