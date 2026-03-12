#pragma once

#include <cstddef>
#include <string_view>

namespace lico {

struct CoreLuaModule {
  std::string_view name;
  std::string_view chunkName;
  const unsigned char* data = nullptr;
  std::size_t size = 0;
};

std::size_t embeddedCoreLuaModuleCount();
const CoreLuaModule* embeddedCoreLuaModules();
const CoreLuaModule* findEmbeddedCoreLuaModule(std::string_view name);

}  // namespace lico
