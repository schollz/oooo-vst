#include <atomic>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <thread>

#include "lico/runtime.hpp"

namespace {
std::atomic<bool> gRun{true};

void handleSignal(int) {
  gRun = false;
}
}  // namespace

int main(int argc, char** argv) {
  int port = 17321;
  if (const char* env = std::getenv("LICO_PORT")) {
    port = std::atoi(env);
  }
  if (argc > 1) {
    port = std::atoi(argv[1]);
  }

  std::signal(SIGINT, handleSignal);
  std::signal(SIGTERM, handleSignal);

  try {
    lico::RuntimeServer runtime;
    runtime.start("127.0.0.1", port);
    std::cout << "lico-runtime listening on http://127.0.0.1:" << port
              << " (ws://127.0.0.1:" << port << ")\n";

    while (gRun.load()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }

    runtime.stop();
  } catch (const std::exception& e) {
    std::cerr << "runtime error: " << e.what() << "\n";
    return 1;
  }

  return 0;
}
