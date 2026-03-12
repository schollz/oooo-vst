#include "lico/protocol.hpp"

#include <stdexcept>

namespace lico {

bool isCommand(const Json& msg, const char* type) {
  return msg.is_object() && msg.value("type", "") == type;
}

std::string requireString(const Json& obj, const char* key) {
  if (!obj.contains(key) || !obj.at(key).is_string()) {
    throw std::runtime_error(std::string("missing or invalid string key: ") + key);
  }
  return obj.at(key).get<std::string>();
}

Json makeError(const std::string& message, const std::string& requestId) {
  Json out = {
      {"type", "error"},
      {"ok", false},
      {"message", message},
  };
  if (!requestId.empty()) {
    out["requestId"] = requestId;
  }
  return out;
}

Json makeResult(const std::string& requestId, const Json& values) {
  Json out = {
      {"type", "result"},
      {"requestId", requestId},
      {"ok", true},
  };
  if (!values.empty()) {
    out["values"] = values;
  }
  return out;
}

}  // namespace lico
