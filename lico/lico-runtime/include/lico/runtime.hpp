#pragma once

#include <memory>
#include <stdexcept>
#include <string>

#include "lico/runtime_host_api.hpp"

namespace lico {

enum class RuntimeStartErrorCode {
  Unknown = 0,
  AddressInUse = 1
};

class RuntimeStartError final : public std::runtime_error {
 public:
  RuntimeStartError(RuntimeStartErrorCode code, std::string message);

  RuntimeStartErrorCode code() const noexcept;
  bool isAddressInUse() const noexcept;

 private:
  RuntimeStartErrorCode code_ = RuntimeStartErrorCode::Unknown;
};

struct RuntimeServerOptions {
  std::unique_ptr<RuntimeHostApi> hostApi;
};

class RuntimeServer {
 public:
  explicit RuntimeServer(RuntimeServerOptions options = {});
  ~RuntimeServer();

  RuntimeServer(const RuntimeServer&) = delete;
  RuntimeServer& operator=(const RuntimeServer&) = delete;

  void start(const std::string& host, int port);
  void stop();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace lico
