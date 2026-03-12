#pragma once

#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace lico {

using Json = nlohmann::json;

struct CompletionItem {
  std::string label;
  std::string kind;
  std::string detail;
  std::string insertText;
};

struct CompletionRequest {
  std::string requestId;
  std::string code;
  int line = 1;
  int column = 1;
  std::string filename;
  int maxItems = 64;
};

struct ExecRequest {
  std::string requestId;
  std::string code;
  std::string filename;
};

bool isCommand(const Json& msg, const char* type);
std::string requireString(const Json& obj, const char* key);
Json makeError(const std::string& message, const std::string& requestId = "");
Json makeResult(const std::string& requestId, const Json& values = Json::object());

}  // namespace lico
