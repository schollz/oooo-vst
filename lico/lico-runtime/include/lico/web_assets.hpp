#pragma once

#include <cstddef>
#include <string_view>

namespace lico {

struct WebAsset {
  std::string_view path;
  std::string_view contentType;
  const unsigned char* data = nullptr;
  std::size_t size = 0;
};

bool hasEmbeddedWebAssets();
const WebAsset* findEmbeddedWebAsset(std::string_view path);

}  // namespace lico
