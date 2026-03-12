#include "lico/web_assets.hpp"

#include <string_view>

namespace lico {

bool hasEmbeddedWebAssets() {
  return false;
}

const WebAsset* findEmbeddedWebAsset(std::string_view) {
  return nullptr;
}

}  // namespace lico
