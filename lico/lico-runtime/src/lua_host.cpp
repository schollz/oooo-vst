#include "lico/lua_host.hpp"

#include "lico/core_lua_modules.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <limits>
#include <optional>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

extern "C" {
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

namespace lico {
namespace {

constexpr const char* kBuiltinClockMetroLua = R"LUA(
clock = {}
clock.threads = {}

local clock_id_counter = 1
local function new_id()
  local id = clock_id_counter
  clock_id_counter = clock_id_counter + 1
  return id
end

clock.run = function(f, ...)
  local coro = coroutine.create(f)
  local coro_id = new_id()
  clock.threads[coro_id] = coro
  clock.resume(coro_id, ...)
  return coro_id
end

clock.cancel = function(coro_id)
  lico.clock_cancel(coro_id)
  clock.threads[coro_id] = nil
end

local SCHEDULE_SLEEP = 0
local SCHEDULE_SYNC = 1

clock.sleep = function(...)
  return coroutine.yield(SCHEDULE_SLEEP, ...)
end

clock.sync = function(...)
  return coroutine.yield(SCHEDULE_SYNC, ...)
end

clock.resume = function(coro_id, ...)
  local coro = clock.threads[coro_id]
  if coro == nil then
    return
  end

  local result, mode, time, offset = coroutine.resume(coro, ...)

  if coroutine.status(coro) == "dead" then
    if result then
      clock.cancel(coro_id)
    else
      error(mode)
    end
  else
    if result and mode ~= nil then
      if mode == SCHEDULE_SLEEP then
        lico.clock_schedule_sleep(coro_id, time)
      elseif mode == SCHEDULE_SYNC then
        lico.clock_schedule_sync(coro_id, time, offset)
      else
        error('invalid clock scheduler mode')
      end
    end
  end
end

clock.clear = function()
  for id, coro in pairs(clock.threads) do
    if coro then
      clock.cancel(id)
    end
  end
  clock.transport.start = nil
  clock.transport.stop = nil
end

clock.set_source = function(source)
  if type(source) == "number" then
    lico.clock_set_source(source)
  elseif source == "internal" then
    lico.clock_set_source(0)
  elseif source == "midi" then
    lico.clock_set_source(1)
  else
    error("unknown clock source: " .. tostring(source))
  end
end

clock.get_beats = function()
  return lico.clock_get_time_beats()
end

clock.get_tempo = function()
  return lico.clock_get_tempo()
end

clock.get_beat_sec = function()
  return 60.0 / clock.get_tempo()
end

clock.transport = {}
clock.transport.start = nil
clock.transport.stop = nil

clock.internal = {}
clock.internal.set_tempo = function(bpm)
  return lico.clock_internal_set_tempo(bpm)
end
clock.internal.start = function()
  return lico.clock_internal_start()
end
clock.internal.stop = function()
  return lico.clock_internal_stop()
end

metro = {}
metro.event = {}
metro.event.tick = function(i, stage) end

metro.start = function(index, time_sec, count, stage)
  return lico.metro_start(index, time_sec, count, stage)
end

metro.stop = function(index)
  return lico.metro_stop(index)
end

metro.clear = function()
  return lico.metro_clear()
end
)LUA";

constexpr const char* kBuiltinCoreLibBootstrap = R"LUA(
local core_path = os.getenv("LICO_CORE_LUA_PATH")
if core_path ~= nil and core_path ~= "" then
  package.path = core_path .. "/?.lua;" .. package.path
end

if params == nil then
  params = {
    set = function(_, _) end
  }
end

if _norns == nil then
  _norns = {
    get_time = function()
      local t = os.clock()
      local s = math.floor(t)
      local us = math.floor((t - s) * 1000000)
      return s, us
    end,
    screen_text_extents = function(text)
      return string.len(tostring(text))
    end
  }
end

local ok_util, util_mod = pcall(require, "util")
if ok_util then
  util = util_mod
else
  error("failed to load core lib util: " .. tostring(util_mod))
end

local ok_musicutil, musicutil_mod = pcall(require, "musicutil")
if ok_musicutil then
  musicutil = musicutil_mod
  MusicUtil = musicutil_mod
else
  error("failed to load core lib musicutil: " .. tostring(musicutil_mod))
end

local ok_sequins, sequins_mod = pcall(require, "sequins")
if ok_sequins then
  sequins = sequins_mod
  S = sequins_mod
else
  error("failed to load core lib sequins: " .. tostring(sequins_mod))
end

local ok_lattice, lattice_mod = pcall(require, "lattice")
if ok_lattice then
  lattice = lattice_mod
  Lattice = lattice_mod
else
  error("failed to load core lib lattice: " .. tostring(lattice_mod))
end
)LUA";

int l_requireEmbeddedCoreModule(lua_State* l) {
  const char* moduleName = luaL_checkstring(l, 1);
  if (moduleName == nullptr || moduleName[0] == '\0') {
    return luaL_error(l, "embedded core module name is empty");
  }

  const CoreLuaModule* module = findEmbeddedCoreLuaModule(moduleName);
  if (module == nullptr) {
    return luaL_error(l, "embedded core module not found: %s", moduleName);
  }

  const int loadStatus = luaL_loadbuffer(l,
                                         reinterpret_cast<const char*>(module->data),
                                         module->size,
                                         module->chunkName.data());
  if (loadStatus != LUA_OK) {
    return lua_error(l);
  }

  if (lua_pcall(l, 0, 1, 0) != LUA_OK) {
    return lua_error(l);
  }

  return 1;
}

void registerEmbeddedCoreLuaModules(lua_State* l) {
  const std::size_t moduleCount = embeddedCoreLuaModuleCount();
  const CoreLuaModule* modules = embeddedCoreLuaModules();
  if (moduleCount == 0 || modules == nullptr) {
    throw std::runtime_error("no embedded core lua modules available");
  }

  lua_getglobal(l, "package");
  if (!lua_istable(l, -1)) {
    lua_pop(l, 1);
    throw std::runtime_error("lua package table not available");
  }

  lua_getfield(l, -1, "preload");
  if (!lua_istable(l, -1)) {
    lua_pop(l, 2);
    throw std::runtime_error("lua package.preload table not available");
  }

  for (std::size_t i = 0; i < moduleCount; ++i) {
    lua_pushlstring(l, modules[i].name.data(), modules[i].name.size());
    lua_pushcfunction(l, &l_requireEmbeddedCoreModule);
    lua_settable(l, -3);
  }

  lua_pop(l, 2);
}

void pushHostClosure(lua_State* l, lua_CFunction fn, LuaHost* host) {
  lua_pushlightuserdata(l, host);
  lua_pushcclosure(l, fn, 1);
}

void pushLuaError(lua_State* l, const std::string& err) {
  lua_pushnil(l);
  lua_pushstring(l, err.c_str());
}

std::optional<double> getOptionalNumberField(lua_State* l, int index, const char* key) {
  lua_getfield(l, index, key);
  if (lua_isnil(l, -1)) {
    lua_pop(l, 1);
    return std::nullopt;
  }
  if (!lua_isnumber(l, -1)) {
    lua_pop(l, 1);
    return std::numeric_limits<double>::quiet_NaN();
  }
  const double value = lua_tonumber(l, -1);
  lua_pop(l, 1);
  return value;
}

bool parseOptionalNumberField(lua_State* l, int index, const char* key, std::optional<double>& out) {
  const auto v = getOptionalNumberField(l, index, key);
  if (v.has_value() && std::isnan(*v)) {
    return false;
  }
  out = v;
  return true;
}

bool parseOptionalNumberFieldWithAlias(lua_State* l,
                                       int index,
                                       const char* key,
                                       const char* alias,
                                       std::optional<double>& out) {
  std::optional<double> primary;
  if (!parseOptionalNumberField(l, index, key, primary)) {
    return false;
  }
  std::optional<double> secondary;
  if (!parseOptionalNumberField(l, index, alias, secondary)) {
    return false;
  }
  out = primary.has_value() ? primary : secondary;
  return true;
}

bool parseOptionalBooleanField(lua_State* l, int index, const char* key, std::optional<bool>& out) {
  lua_getfield(l, index, key);
  if (lua_isnil(l, -1)) {
    lua_pop(l, 1);
    out = std::nullopt;
    return true;
  }
  if (!lua_isboolean(l, -1)) {
    lua_pop(l, 1);
    return false;
  }
  out = (lua_toboolean(l, -1) != 0);
  lua_pop(l, 1);
  return true;
}

bool parseOptionalBooleanFieldWithAlias(lua_State* l,
                                        int index,
                                        const char* key,
                                        const char* alias,
                                        std::optional<bool>& out) {
  std::optional<bool> primary;
  if (!parseOptionalBooleanField(l, index, key, primary)) {
    return false;
  }
  std::optional<bool> secondary;
  if (!parseOptionalBooleanField(l, index, alias, secondary)) {
    return false;
  }
  out = primary.has_value() ? primary : secondary;
  return true;
}

std::string toIdentifierPrefix(const std::string& code, int line, int column) {
  if (line < 1 || column < 1) {
    return "";
  }

  int curLine = 1;
  size_t lineStart = 0;
  for (size_t i = 0; i < code.size() && curLine < line; ++i) {
    if (code[i] == '\n') {
      curLine++;
      lineStart = i + 1;
    }
  }

  size_t lineEnd = code.find('\n', lineStart);
  if (lineEnd == std::string::npos) {
    lineEnd = code.size();
  }

  size_t lineLen = lineEnd - lineStart;
  size_t cursor = static_cast<size_t>(std::max(1, column) - 1);
  if (cursor > lineLen) {
    cursor = lineLen;
  }

  size_t pos = lineStart + cursor;
  size_t begin = pos;
  while (begin > lineStart) {
    char c = code[begin - 1];
    if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.' || c == ':') {
      begin--;
    } else {
      break;
    }
  }

  return code.substr(begin, pos - begin);
}

std::string codeUptoCursor(const std::string& code, int line, int column) {
  if (line < 1 || column < 1) {
    return code;
  }

  int curLine = 1;
  size_t lineStart = 0;
  for (size_t i = 0; i < code.size() && curLine < line; ++i) {
    if (code[i] == '\n') {
      curLine++;
      lineStart = i + 1;
    }
  }

  size_t lineEnd = code.find('\n', lineStart);
  if (lineEnd == std::string::npos) {
    lineEnd = code.size();
  }

  size_t lineLen = lineEnd - lineStart;
  size_t cursor = static_cast<size_t>(std::max(1, column) - 1);
  if (cursor > lineLen) {
    cursor = lineLen;
  }

  return code.substr(0, lineStart + cursor);
}

std::unordered_map<std::string, std::string> extractLocalAliases(const std::string& codePrefix) {
  std::unordered_map<std::string, std::string> aliases;

  std::regex ctorRegex(
      R"((?:^|\n)\s*local\s+([A-Za-z_][A-Za-z0-9_]*)\s*=\s*([A-Za-z_][A-Za-z0-9_]*)\s*[:.]\s*[A-Za-z_][A-Za-z0-9_]*)");
  std::regex aliasRegex(
      R"((?:^|\n)\s*local\s+([A-Za-z_][A-Za-z0-9_]*)\s*=\s*([A-Za-z_][A-Za-z0-9_]*))");

  for (std::sregex_iterator it(codePrefix.begin(), codePrefix.end(), ctorRegex), end; it != end; ++it) {
    aliases[(*it)[1].str()] = (*it)[2].str();
  }

  for (std::sregex_iterator it(codePrefix.begin(), codePrefix.end(), aliasRegex), end; it != end; ++it) {
    const std::string lhs = (*it)[1].str();
    const std::string rhs = (*it)[2].str();
    if (aliases.find(lhs) == aliases.end()) {
      aliases[lhs] = rhs;
    }
  }

  return aliases;
}

}  // namespace

LuaHost::LuaHost(std::unique_ptr<RuntimeHostApi> hostApi)
    : L_(nullptr), hostApi_(std::move(hostApi)) {
  if (!hostApi_) {
    hostApi_ = makeDefaultRuntimeHostApi();
  }
  initLua();
}

LuaHost::~LuaHost() {
  closeLua();
}

void LuaHost::setConsoleSink(ConsoleSink sink) {
  consoleSink_ = std::move(sink);
}

void LuaHost::setErrorSink(ErrorSink sink) {
  errorSink_ = std::move(sink);
}

void LuaHost::initLua() {
  closeLua();
  L_ = luaL_newstate();
  if (!L_) {
    throw std::runtime_error("failed to create Lua state");
  }

  luaL_openlibs(L_);

#ifdef LICO_SAFE_LUA
  lua_getglobal(L_, "os");
  if (lua_istable(L_, -1)) {
    lua_pushnil(L_);
    lua_setfield(L_, -2, "execute");
    lua_pushnil(L_);
    lua_setfield(L_, -2, "remove");
    lua_pushnil(L_);
    lua_setfield(L_, -2, "rename");
  }
  lua_pop(L_, 1);
#endif

  lua_pushlightuserdata(L_, this);
  lua_setglobal(L_, "__lico_host");

  registerBindings();
  loadBuiltinLua();
}

void LuaHost::closeLua() {
  if (L_) {
    lua_close(L_);
    L_ = nullptr;
  }
}

void LuaHost::registerBindings() {
  lua_newtable(L_);

  lua_pushstring(L_, "clock_schedule_sleep");
  pushHostClosure(L_, &LuaHost::l_clock_schedule_sleep, this);
  lua_settable(L_, -3);

  lua_pushstring(L_, "clock_schedule_sync");
  pushHostClosure(L_, &LuaHost::l_clock_schedule_sync, this);
  lua_settable(L_, -3);

  lua_pushstring(L_, "clock_cancel");
  pushHostClosure(L_, &LuaHost::l_clock_cancel, this);
  lua_settable(L_, -3);

  lua_pushstring(L_, "clock_set_source");
  pushHostClosure(L_, &LuaHost::l_clock_set_source, this);
  lua_settable(L_, -3);

  lua_pushstring(L_, "clock_get_time_beats");
  pushHostClosure(L_, &LuaHost::l_clock_get_beats, this);
  lua_settable(L_, -3);

  lua_pushstring(L_, "clock_get_tempo");
  pushHostClosure(L_, &LuaHost::l_clock_get_tempo, this);
  lua_settable(L_, -3);

  lua_pushstring(L_, "clock_internal_set_tempo");
  pushHostClosure(L_, &LuaHost::l_clock_internal_set_tempo, this);
  lua_settable(L_, -3);

  lua_pushstring(L_, "clock_internal_start");
  pushHostClosure(L_, &LuaHost::l_clock_internal_start, this);
  lua_settable(L_, -3);

  lua_pushstring(L_, "clock_internal_stop");
  pushHostClosure(L_, &LuaHost::l_clock_internal_stop, this);
  lua_settable(L_, -3);

  lua_pushstring(L_, "metro_start");
  pushHostClosure(L_, &LuaHost::l_metro_start, this);
  lua_settable(L_, -3);

  lua_pushstring(L_, "metro_stop");
  pushHostClosure(L_, &LuaHost::l_metro_stop, this);
  lua_settable(L_, -3);

  lua_pushstring(L_, "metro_clear");
  pushHostClosure(L_, &LuaHost::l_metro_clear, this);
  lua_settable(L_, -3);

  lua_setglobal(L_, "lico");

  lua_newtable(L_);

  lua_pushstring(L_, "create");
  pushHostClosure(L_, &LuaHost::l_o_create, this);
  lua_settable(L_, -3);

  lua_pushstring(L_, "duplicate");
  pushHostClosure(L_, &LuaHost::l_o_duplicate, this);
  lua_settable(L_, -3);

  lua_pushstring(L_, "delete");
  pushHostClosure(L_, &LuaHost::l_o_delete, this);
  lua_settable(L_, -3);

  lua_pushstring(L_, "clear");
  pushHostClosure(L_, &LuaHost::l_o_clear, this);
  lua_settable(L_, -3);

  lua_pushstring(L_, "list");
  pushHostClosure(L_, &LuaHost::l_o_list, this);
  lua_settable(L_, -3);

  lua_pushstring(L_, "set");
  pushHostClosure(L_, &LuaHost::l_o_set, this);
  lua_settable(L_, -3);

  lua_pushstring(L_, "get");
  pushHostClosure(L_, &LuaHost::l_o_get, this);
  lua_settable(L_, -3);

  lua_pushstring(L_, "record");
  pushHostClosure(L_, &LuaHost::l_o_record, this);
  lua_settable(L_, -3);

  lua_pushstring(L_, "play");
  pushHostClosure(L_, &LuaHost::l_o_play, this);
  lua_settable(L_, -3);

  lua_pushstring(L_, "jump");
  pushHostClosure(L_, &LuaHost::l_o_jump, this);
  lua_settable(L_, -3);

  lua_pushstring(L_, "jumpn");
  pushHostClosure(L_, &LuaHost::l_o_jumpn, this);
  lua_settable(L_, -3);

  lua_pushstring(L_, "bpm");
  pushHostClosure(L_, &LuaHost::l_o_bpm, this);
  lua_settable(L_, -3);

  lua_setglobal(L_, "o");

  lua_pushcfunction(L_, &LuaHost::l_print);
  lua_setglobal(L_, "print");
}

void LuaHost::loadBuiltinLua() {
  if (luaL_dostring(L_, kBuiltinClockMetroLua) != LUA_OK) {
    std::string msg = lua_tostring(L_, -1);
    lua_pop(L_, 1);
    throw std::runtime_error("failed to load builtin clock/metro lua: " + msg);
  }

  registerEmbeddedCoreLuaModules(L_);
  if (luaL_dostring(L_, kBuiltinCoreLibBootstrap) != LUA_OK) {
    std::string msg = lua_tostring(L_, -1);
    lua_pop(L_, 1);
    throw std::runtime_error("failed to load core lua libs: " + msg);
  }
}

ExecResult LuaHost::runString(const std::string& code, const std::string& chunkName) {
  ExecResult out;

  int load = luaL_loadbuffer(L_, code.c_str(), code.size(), chunkName.c_str());
  if (load != LUA_OK) {
    out.ok = false;
    out.message = lua_tostring(L_, -1);
    lua_pop(L_, 1);
    return out;
  }

  if (lua_pcall(L_, 0, LUA_MULTRET, 0) != LUA_OK) {
    out.ok = false;
    out.message = lua_tostring(L_, -1);
    luaL_traceback(L_, L_, out.message.c_str(), 1);
    out.traceback = lua_tostring(L_, -1);
    lua_pop(L_, 2);
    return out;
  }

  out.ok = true;
  return out;
}

void LuaHost::reset() {
  clock_.clear();
  metro_.clear();
  initLua();
}

void LuaHost::pollSchedulers() {
  clock_.poll([this](int coroId, double value) {
    if (!callClockResume(coroId, value)) {
      emitError("clock.resume callback failed");
    }
  });

  metro_.poll([this](int indexZero, int stageZero) {
    // Lua API is 1-based
    if (!callMetroTick(indexZero + 1, stageZero + 1)) {
      emitError("metro.event.tick callback failed");
    }
  });
}

void LuaHost::emitConsole(const std::string& stream, const std::string& text) const {
  if (consoleSink_) {
    consoleSink_(stream, text);
  }
}

void LuaHost::emitError(const std::string& text) const {
  if (errorSink_) {
    errorSink_(text);
  }
}

bool LuaHost::callClockResume(int coroId, double value) {
  lua_getglobal(L_, "clock");
  if (!lua_istable(L_, -1)) {
    lua_pop(L_, 1);
    return false;
  }
  lua_getfield(L_, -1, "resume");
  lua_remove(L_, -2);
  if (!lua_isfunction(L_, -1)) {
    lua_pop(L_, 1);
    return false;
  }
  lua_pushinteger(L_, coroId);
  lua_pushnumber(L_, value);
  if (lua_pcall(L_, 2, 0, 0) != LUA_OK) {
    std::string msg = lua_tostring(L_, -1);
    lua_pop(L_, 1);
    emitError(msg);
    return false;
  }
  return true;
}

bool LuaHost::callMetroTick(int indexOneBased, int stageOneBased) {
  lua_getglobal(L_, "metro");
  if (!lua_istable(L_, -1)) {
    lua_pop(L_, 1);
    return false;
  }
  lua_getfield(L_, -1, "event");
  lua_remove(L_, -2);
  if (!lua_istable(L_, -1)) {
    lua_pop(L_, 1);
    return false;
  }
  lua_getfield(L_, -1, "tick");
  lua_remove(L_, -2);
  if (!lua_isfunction(L_, -1)) {
    lua_pop(L_, 1);
    return false;
  }
  lua_pushinteger(L_, indexOneBased);
  lua_pushinteger(L_, stageOneBased);
  if (lua_pcall(L_, 2, 0, 0) != LUA_OK) {
    std::string msg = lua_tostring(L_, -1);
    lua_pop(L_, 1);
    emitError(msg);
    return false;
  }
  return true;
}

bool LuaHost::callClockTransport(const char* funcName) {
  lua_getglobal(L_, "clock");
  if (!lua_istable(L_, -1)) {
    lua_pop(L_, 1);
    return false;
  }
  lua_getfield(L_, -1, "transport");
  lua_remove(L_, -2);
  if (!lua_istable(L_, -1)) {
    lua_pop(L_, 1);
    return false;
  }
  lua_getfield(L_, -1, funcName);
  lua_remove(L_, -2);

  if (lua_isnil(L_, -1)) {
    lua_pop(L_, 1);
    return true;
  }

  if (!lua_isfunction(L_, -1)) {
    lua_pop(L_, 1);
    return false;
  }

  if (lua_pcall(L_, 0, 0, 0) != LUA_OK) {
    std::string msg = lua_tostring(L_, -1);
    lua_pop(L_, 1);
    emitError(msg);
    return false;
  }

  return true;
}

LuaHost* LuaHost::fromLuaUpvalue(lua_State* l) {
  auto* ptr = static_cast<LuaHost*>(lua_touserdata(l, lua_upvalueindex(1)));
  return ptr;
}

int LuaHost::l_clock_schedule_sleep(lua_State* l) {
  LuaHost* host = fromLuaUpvalue(l);
  int coroId = static_cast<int>(luaL_checkinteger(l, 1));
  double sec = luaL_checknumber(l, 2);
  host->clock_.scheduleSleep(coroId, sec);
  return 0;
}

int LuaHost::l_clock_schedule_sync(lua_State* l) {
  LuaHost* host = fromLuaUpvalue(l);
  int coroId = static_cast<int>(luaL_checkinteger(l, 1));
  double beat = luaL_checknumber(l, 2);
  double offset = luaL_optnumber(l, 3, 0.0);
  host->clock_.scheduleSync(coroId, beat, offset);
  return 0;
}

int LuaHost::l_clock_cancel(lua_State* l) {
  LuaHost* host = fromLuaUpvalue(l);
  int coroId = static_cast<int>(luaL_checkinteger(l, 1));
  host->clock_.cancel(coroId);
  return 0;
}

int LuaHost::l_clock_set_source(lua_State* l) {
  LuaHost* host = fromLuaUpvalue(l);
  int source = static_cast<int>(luaL_checkinteger(l, 1));
  if (source == 0) {
    host->clock_.setSourceInternal();
    return 0;
  }

  if (source == 1) {
    host->clock_.setSourceMidi();
    host->emitConsole("info", "clock source 'midi' is unsupported in first pass");
    return 0;
  }

  return luaL_error(l, "invalid clock source");
}

int LuaHost::l_clock_get_beats(lua_State* l) {
  LuaHost* host = fromLuaUpvalue(l);
  lua_pushnumber(l, host->clock_.getBeats());
  return 1;
}

int LuaHost::l_clock_get_tempo(lua_State* l) {
  LuaHost* host = fromLuaUpvalue(l);
  lua_pushnumber(l, host->clock_.getTempo());
  return 1;
}

int LuaHost::l_clock_internal_set_tempo(lua_State* l) {
  LuaHost* host = fromLuaUpvalue(l);
  double bpm = luaL_checknumber(l, 1);
  host->clock_.setTempo(bpm);
  return 0;
}

int LuaHost::l_clock_internal_start(lua_State* l) {
  LuaHost* host = fromLuaUpvalue(l);
  host->clock_.startInternal();
  host->callClockTransport("start");
  return 0;
}

int LuaHost::l_clock_internal_stop(lua_State* l) {
  LuaHost* host = fromLuaUpvalue(l);
  host->clock_.stopInternal();
  host->callClockTransport("stop");
  return 0;
}

int LuaHost::l_metro_start(lua_State* l) {
  LuaHost* host = fromLuaUpvalue(l);
  int indexOneBased = static_cast<int>(luaL_checkinteger(l, 1));
  double seconds = luaL_checknumber(l, 2);
  int count = static_cast<int>(luaL_checkinteger(l, 3));
  int stage = static_cast<int>(luaL_checkinteger(l, 4));

  int indexZero = std::max(0, indexOneBased - 1);
  host->metro_.start(indexZero, seconds, count, stage);
  return 0;
}

int LuaHost::l_metro_stop(lua_State* l) {
  LuaHost* host = fromLuaUpvalue(l);
  int indexOneBased = static_cast<int>(luaL_checkinteger(l, 1));
  int indexZero = std::max(0, indexOneBased - 1);
  host->metro_.stop(indexZero);
  return 0;
}

int LuaHost::l_metro_clear(lua_State* l) {
  LuaHost* host = fromLuaUpvalue(l);
  host->metro_.clear();
  return 0;
}

int LuaHost::l_o_create(lua_State* l) {
  LuaHost* host = fromLuaUpvalue(l);
  if (lua_gettop(l) > 0 && !lua_istable(l, 1)) {
    pushLuaError(l, "o.create expects table options");
    return 2;
  }

  LoopSpec spec;
  if (lua_istable(l, 1)) {
    const auto beats = getOptionalNumberField(l, 1, "beats");
    const auto seconds = getOptionalNumberField(l, 1, "seconds");
    const auto fade = getOptionalNumberField(l, 1, "fade");
    const auto pre = getOptionalNumberField(l, 1, "pre");
    const auto preSlew = getOptionalNumberField(l, 1, "pre_slew");
    const auto rec = getOptionalNumberField(l, 1, "rec");
    const auto recSlew = getOptionalNumberField(l, 1, "rec_slew");
    const auto db = getOptionalNumberField(l, 1, "db");
    const auto dbSlew = getOptionalNumberField(l, 1, "db_slew");
    const auto pan = getOptionalNumberField(l, 1, "pan");
    const auto panSlew = getOptionalNumberField(l, 1, "pan_slew");
    const auto rvSend = getOptionalNumberField(l, 1, "rv_send");
    std::optional<double> rate;
    std::optional<double> panLfoPeriod;
    std::optional<double> panLfoMin;
    std::optional<double> panLfoMax;
    std::optional<bool> panLfoActive;
    std::optional<double> dbLfoPeriod;
    std::optional<double> dbLfoMin;
    std::optional<double> dbLfoMax;
    std::optional<bool> dbLfoActive;
    std::optional<double> lengthLfoPeriod;
    std::optional<double> lengthLfoMin;
    std::optional<double> lengthLfoMax;
    std::optional<bool> lengthLfoActive;
    std::optional<double> startLfoPeriod;
    std::optional<double> startLfoMin;
    std::optional<double> startLfoMax;
    std::optional<bool> startLfoActive;
    std::optional<double> rateLfoPeriod;
    std::optional<double> rateLfoMin;
    std::optional<double> rateLfoMax;
    std::optional<bool> rateLfoActive;

    if (!parseOptionalNumberField(l, 1, "rate", rate)
        || !parseOptionalNumberField(l, 1, "pan_lfo_period", panLfoPeriod)
        || !parseOptionalNumberField(l, 1, "pan_lfo_min", panLfoMin)
        || !parseOptionalNumberField(l, 1, "pan_lfo_max", panLfoMax)
        || !parseOptionalNumberField(l, 1, "db_lfo_period", dbLfoPeriod)
        || !parseOptionalNumberField(l, 1, "db_lfo_min", dbLfoMin)
        || !parseOptionalNumberField(l, 1, "db_lfo_max", dbLfoMax)
        || !parseOptionalNumberField(l, 1, "length_lfo_period", lengthLfoPeriod)
        || !parseOptionalNumberField(l, 1, "length_lfo_min", lengthLfoMin)
        || !parseOptionalNumberField(l, 1, "length_lfo_max", lengthLfoMax)
        || !parseOptionalNumberField(l, 1, "start_lfo_period", startLfoPeriod)
        || !parseOptionalNumberField(l, 1, "start_lfo_min", startLfoMin)
        || !parseOptionalNumberField(l, 1, "start_lfo_max", startLfoMax)
        || !parseOptionalNumberFieldWithAlias(l, 1, "rate_lfo_period", "lfo_period", rateLfoPeriod)
        || !parseOptionalNumberFieldWithAlias(l, 1, "rate_lfo_min", "lfo_min", rateLfoMin)
        || !parseOptionalNumberFieldWithAlias(l, 1, "rate_lfo_max", "lfo_max", rateLfoMax)) {
      pushLuaError(l, "o.create options must be numeric");
      return 2;
    }
    if (!parseOptionalBooleanField(l, 1, "pan_lfo_active", panLfoActive)) {
      pushLuaError(l, "pan_lfo_active must be boolean");
      return 2;
    }
    if (!parseOptionalBooleanField(l, 1, "db_lfo_active", dbLfoActive)) {
      pushLuaError(l, "db_lfo_active must be boolean");
      return 2;
    }
    if (!parseOptionalBooleanField(l, 1, "length_lfo_active", lengthLfoActive)) {
      pushLuaError(l, "length_lfo_active must be boolean");
      return 2;
    }
    if (!parseOptionalBooleanField(l, 1, "start_lfo_active", startLfoActive)) {
      pushLuaError(l, "start_lfo_active must be boolean");
      return 2;
    }
    if (!parseOptionalBooleanFieldWithAlias(l, 1, "rate_lfo_active", "lfo_active", rateLfoActive)) {
      pushLuaError(l, "rate_lfo_active must be boolean");
      return 2;
    }

    const auto isBad = [](const std::optional<double>& v) { return v.has_value() && std::isnan(*v); };
    if (isBad(beats) || isBad(seconds) || isBad(fade) || isBad(pre) || isBad(preSlew) || isBad(rec) ||
        isBad(recSlew) || isBad(db) || isBad(dbSlew) || isBad(pan) || isBad(panSlew) || isBad(rvSend)) {
      pushLuaError(l, "o.create options must be numeric");
      return 2;
    }

    if (fade.has_value()) {
      spec.fade = *fade;
    }
    if (pre.has_value()) {
      spec.pre = *pre;
    }
    if (preSlew.has_value()) {
      spec.preSlew = *preSlew;
    }
    if (rec.has_value()) {
      spec.rec = *rec;
    }
    if (recSlew.has_value()) {
      spec.recSlew = *recSlew;
    }
    if (db.has_value()) {
      spec.db = *db;
    }
    if (dbSlew.has_value()) {
      spec.dbSlew = *dbSlew;
    }
    if (pan.has_value()) {
      spec.pan = *pan;
    }
    if (panSlew.has_value()) {
      spec.panSlew = *panSlew;
    }
    if (rvSend.has_value()) {
      spec.rvSend = *rvSend;
    }
    if (panLfoPeriod.has_value()) {
      spec.panLfoPeriod = *panLfoPeriod;
    }
    if (panLfoMin.has_value()) {
      spec.panLfoMin = *panLfoMin;
    }
    if (panLfoMax.has_value()) {
      spec.panLfoMax = *panLfoMax;
    }
    if (panLfoActive.has_value()) {
      spec.panLfoActive = *panLfoActive;
    }
    if (dbLfoPeriod.has_value()) {
      spec.dbLfoPeriod = *dbLfoPeriod;
    }
    if (dbLfoMin.has_value()) {
      spec.dbLfoMin = *dbLfoMin;
    }
    if (dbLfoMax.has_value()) {
      spec.dbLfoMax = *dbLfoMax;
    }
    if (dbLfoActive.has_value()) {
      spec.dbLfoActive = *dbLfoActive;
    }
    if (lengthLfoPeriod.has_value()) {
      spec.lengthLfoPeriod = *lengthLfoPeriod;
    }
    if (lengthLfoMin.has_value()) {
      spec.lengthLfoMin = *lengthLfoMin;
    }
    if (lengthLfoMax.has_value()) {
      spec.lengthLfoMax = *lengthLfoMax;
    }
    if (lengthLfoActive.has_value()) {
      spec.lengthLfoActive = *lengthLfoActive;
    }
    if (startLfoPeriod.has_value()) {
      spec.startLfoPeriod = *startLfoPeriod;
    }
    if (startLfoMin.has_value()) {
      spec.startLfoMin = *startLfoMin;
    }
    if (startLfoMax.has_value()) {
      spec.startLfoMax = *startLfoMax;
    }
    if (startLfoActive.has_value()) {
      spec.startLfoActive = *startLfoActive;
    }
    if (rate.has_value()) {
      spec.rate = *rate;
    }
    if (rateLfoPeriod.has_value()) {
      spec.rateLfoPeriod = *rateLfoPeriod;
    }
    if (rateLfoMin.has_value()) {
      spec.rateLfoMin = *rateLfoMin;
    }
    if (rateLfoMax.has_value()) {
      spec.rateLfoMax = *rateLfoMax;
    }
    if (rateLfoActive.has_value()) {
      spec.rateLfoActive = *rateLfoActive;
    }

    if (beats.has_value() && *beats > 0.0) {
      const auto bpmResult = host->hostApi_->getBpm();
      if (!bpmResult.ok) {
        pushLuaError(l, bpmResult.error);
        return 2;
      }
      spec.seconds = (*beats) * 60.0 / bpmResult.value;
    } else if (seconds.has_value() && *seconds > 0.0) {
      spec.seconds = *seconds;
    }
  }

  if (!(spec.seconds > 0.0)) {
    spec.seconds = 10.0;
  }

  const auto created = host->hostApi_->createLoop(spec);
  if (!created.ok) {
    pushLuaError(l, created.error);
    return 2;
  }
  lua_pushinteger(l, created.value);
  return 1;
}

int LuaHost::l_o_duplicate(lua_State* l) {
  LuaHost* host = fromLuaUpvalue(l);
  const int loopId = static_cast<int>(luaL_checkinteger(l, 1));
  const auto duplicated = host->hostApi_->duplicateLoop(loopId);
  if (!duplicated.ok) {
    pushLuaError(l, duplicated.error);
    return 2;
  }
  lua_pushinteger(l, duplicated.value);
  return 1;
}

int LuaHost::l_o_delete(lua_State* l) {
  LuaHost* host = fromLuaUpvalue(l);
  const int loopId = static_cast<int>(luaL_checkinteger(l, 1));
  const auto status = host->hostApi_->deleteLoop(loopId);
  if (!status.ok) {
    pushLuaError(l, status.error);
    return 2;
  }
  lua_pushboolean(l, 1);
  return 1;
}

int LuaHost::l_o_clear(lua_State* l) {
  LuaHost* host = fromLuaUpvalue(l);
  const int loopId = static_cast<int>(luaL_checkinteger(l, 1));
  const auto status = host->hostApi_->clearLoop(loopId);
  if (!status.ok) {
    pushLuaError(l, status.error);
    return 2;
  }
  lua_pushboolean(l, 1);
  return 1;
}

int LuaHost::l_o_list(lua_State* l) {
  LuaHost* host = fromLuaUpvalue(l);
  const auto listResult = host->hostApi_->listLoops();
  if (!listResult.ok) {
    pushLuaError(l, listResult.error);
    return 2;
  }
  lua_newtable(l);
  int idx = 1;
  for (const int loopId : listResult.value) {
    lua_pushinteger(l, idx++);
    lua_pushinteger(l, loopId);
    lua_settable(l, -3);
  }
  return 1;
}

int LuaHost::l_o_set(lua_State* l) {
  LuaHost* host = fromLuaUpvalue(l);
  const int argc = lua_gettop(l);

  if (argc == 1 && lua_istable(l, 1)) {
    EngineProps props;
    const auto parse = [&](const char* key, std::optional<double>& out) -> bool {
      const auto v = getOptionalNumberField(l, 1, key);
      if (v.has_value() && std::isnan(*v)) {
        return false;
      }
      out = v;
      return true;
    };

    if (!parse("in_db", props.inDb) || !parse("dry_db", props.dryDb) || !parse("wet_db", props.wetDb) ||
        !parse("in_db_slew", props.inDbSlew) || !parse("dry_db_slew", props.dryDbSlew) ||
        !parse("wet_db_slew", props.wetDbSlew) || !parse("rv_predelay", props.rvPredelay) ||
        !parse("rv_predelay_slew", props.rvPredelaySlew) || !parse("rv_in", props.rvIn) ||
        !parse("rv_in_slew", props.rvInSlew) || !parse("rv_lpf", props.rvLpf) ||
        !parse("rv_lpf_slew", props.rvLpfSlew) || !parse("rv_hpf", props.rvHpf) ||
        !parse("rv_hpf_slew", props.rvHpfSlew) || !parse("rv_damp", props.rvDamp) ||
        !parse("rv_damp_slew", props.rvDampSlew) || !parse("rv_mod_freq", props.rvModFreq) ||
        !parse("rv_mod_freq_slew", props.rvModFreqSlew) || !parse("rv_mod_depth", props.rvModDepth) ||
        !parse("rv_mod_depth_slew", props.rvModDepthSlew)) {
      pushLuaError(l, "engine property values must be numeric");
      return 2;
    }

    const auto status = host->hostApi_->setEngine(props);
    if (!status.ok) {
      pushLuaError(l, status.error);
      return 2;
    }
    lua_pushboolean(l, 1);
    return 1;
  }

  if (argc == 2 && lua_isnumber(l, 1) && lua_istable(l, 2)) {
    const int loopId = static_cast<int>(lua_tointeger(l, 1));
    LoopProps props;
    if (!parseOptionalNumberField(l, 2, "seconds", props.seconds)
        || !parseOptionalNumberField(l, 2, "fade", props.fade)
        || !parseOptionalNumberField(l, 2, "pre", props.pre)
        || !parseOptionalNumberField(l, 2, "pre_slew", props.preSlew)
        || !parseOptionalNumberField(l, 2, "rec", props.rec)
        || !parseOptionalNumberField(l, 2, "rec_slew", props.recSlew)
        || !parseOptionalNumberField(l, 2, "db", props.db)
        || !parseOptionalNumberField(l, 2, "db_slew", props.dbSlew)
        || !parseOptionalNumberField(l, 2, "pan", props.pan)
        || !parseOptionalNumberField(l, 2, "pan_slew", props.panSlew)
        || !parseOptionalNumberField(l, 2, "rv_send", props.rvSend)
        || !parseOptionalNumberField(l, 2, "pan_lfo_period", props.panLfoPeriod)
        || !parseOptionalNumberField(l, 2, "pan_lfo_min", props.panLfoMin)
        || !parseOptionalNumberField(l, 2, "pan_lfo_max", props.panLfoMax)
        || !parseOptionalNumberField(l, 2, "db_lfo_period", props.dbLfoPeriod)
        || !parseOptionalNumberField(l, 2, "db_lfo_min", props.dbLfoMin)
        || !parseOptionalNumberField(l, 2, "db_lfo_max", props.dbLfoMax)
        || !parseOptionalNumberField(l, 2, "length_lfo_period", props.lengthLfoPeriod)
        || !parseOptionalNumberField(l, 2, "length_lfo_min", props.lengthLfoMin)
        || !parseOptionalNumberField(l, 2, "length_lfo_max", props.lengthLfoMax)
        || !parseOptionalNumberField(l, 2, "start_lfo_period", props.startLfoPeriod)
        || !parseOptionalNumberField(l, 2, "start_lfo_min", props.startLfoMin)
        || !parseOptionalNumberField(l, 2, "start_lfo_max", props.startLfoMax)
        || !parseOptionalNumberField(l, 2, "rate", props.rate)
        || !parseOptionalNumberFieldWithAlias(l, 2, "rate_lfo_period", "lfo_period", props.rateLfoPeriod)
        || !parseOptionalNumberFieldWithAlias(l, 2, "rate_lfo_min", "lfo_min", props.rateLfoMin)
        || !parseOptionalNumberFieldWithAlias(l, 2, "rate_lfo_max", "lfo_max", props.rateLfoMax)) {
      pushLuaError(l, "loop property values must be numeric");
      return 2;
    }
    if (!parseOptionalBooleanField(l, 2, "pan_lfo_active", props.panLfoActive)) {
      pushLuaError(l, "pan_lfo_active must be boolean");
      return 2;
    }
    if (!parseOptionalBooleanField(l, 2, "db_lfo_active", props.dbLfoActive)) {
      pushLuaError(l, "db_lfo_active must be boolean");
      return 2;
    }
    if (!parseOptionalBooleanField(l, 2, "length_lfo_active", props.lengthLfoActive)) {
      pushLuaError(l, "length_lfo_active must be boolean");
      return 2;
    }
    if (!parseOptionalBooleanField(l, 2, "start_lfo_active", props.startLfoActive)) {
      pushLuaError(l, "start_lfo_active must be boolean");
      return 2;
    }
    if (!parseOptionalBooleanFieldWithAlias(l, 2, "rate_lfo_active", "lfo_active", props.rateLfoActive)) {
      pushLuaError(l, "rate_lfo_active must be boolean");
      return 2;
    }

    const auto beats = getOptionalNumberField(l, 2, "beats");
    if (beats.has_value()) {
      if (std::isnan(*beats)) {
        pushLuaError(l, "beats must be numeric");
        return 2;
      }
      if (*beats > 0.0) {
        const auto bpmResult = host->hostApi_->getBpm();
        if (!bpmResult.ok) {
          pushLuaError(l, bpmResult.error);
          return 2;
        }
        props.seconds = (*beats) * 60.0 / bpmResult.value;
      }
    }

    const auto status = host->hostApi_->setLoop(loopId, props);
    if (!status.ok) {
      pushLuaError(l, status.error);
      return 2;
    }
    lua_pushboolean(l, 1);
    return 1;
  }

  pushLuaError(l, "o.set expects o.set(props) or o.set(loop_id, props)");
  return 2;
}

int LuaHost::l_o_get(lua_State* l) {
  LuaHost* host = fromLuaUpvalue(l);
  const int argc = lua_gettop(l);

  if (argc == 0) {
    const auto engine = host->hostApi_->getEngine();
    if (!engine.ok) {
      pushLuaError(l, engine.error);
      return 2;
    }
    lua_newtable(l);
    lua_pushnumber(l, engine.value.inDb);
    lua_setfield(l, -2, "in_db");
    lua_pushnumber(l, engine.value.dryDb);
    lua_setfield(l, -2, "dry_db");
    lua_pushnumber(l, engine.value.wetDb);
    lua_setfield(l, -2, "wet_db");
    lua_pushnumber(l, engine.value.inDbSlew);
    lua_setfield(l, -2, "in_db_slew");
    lua_pushnumber(l, engine.value.dryDbSlew);
    lua_setfield(l, -2, "dry_db_slew");
    lua_pushnumber(l, engine.value.wetDbSlew);
    lua_setfield(l, -2, "wet_db_slew");
    lua_pushnumber(l, engine.value.rvPredelay);
    lua_setfield(l, -2, "rv_predelay");
    lua_pushnumber(l, engine.value.rvPredelaySlew);
    lua_setfield(l, -2, "rv_predelay_slew");
    lua_pushnumber(l, engine.value.rvIn);
    lua_setfield(l, -2, "rv_in");
    lua_pushnumber(l, engine.value.rvInSlew);
    lua_setfield(l, -2, "rv_in_slew");
    lua_pushnumber(l, engine.value.rvLpf);
    lua_setfield(l, -2, "rv_lpf");
    lua_pushnumber(l, engine.value.rvLpfSlew);
    lua_setfield(l, -2, "rv_lpf_slew");
    lua_pushnumber(l, engine.value.rvHpf);
    lua_setfield(l, -2, "rv_hpf");
    lua_pushnumber(l, engine.value.rvHpfSlew);
    lua_setfield(l, -2, "rv_hpf_slew");
    lua_pushnumber(l, engine.value.rvDamp);
    lua_setfield(l, -2, "rv_damp");
    lua_pushnumber(l, engine.value.rvDampSlew);
    lua_setfield(l, -2, "rv_damp_slew");
    lua_pushnumber(l, engine.value.rvModFreq);
    lua_setfield(l, -2, "rv_mod_freq");
    lua_pushnumber(l, engine.value.rvModFreqSlew);
    lua_setfield(l, -2, "rv_mod_freq_slew");
    lua_pushnumber(l, engine.value.rvModDepth);
    lua_setfield(l, -2, "rv_mod_depth");
    lua_pushnumber(l, engine.value.rvModDepthSlew);
    lua_setfield(l, -2, "rv_mod_depth_slew");
    lua_pushnumber(l, engine.value.bpm);
    lua_setfield(l, -2, "bpm");
    return 1;
  }

  if (argc == 1 && lua_isnumber(l, 1)) {
    const int loopId = static_cast<int>(lua_tointeger(l, 1));
    const auto loop = host->hostApi_->getLoop(loopId);
    if (!loop.ok) {
      pushLuaError(l, loop.error);
      return 2;
    }
    lua_newtable(l);
    lua_pushinteger(l, loop.value.loopId);
    lua_setfield(l, -2, "loop_id");
    lua_pushboolean(l, loop.value.playing);
    lua_setfield(l, -2, "playing");
    lua_pushboolean(l, loop.value.recording);
    lua_setfield(l, -2, "recording");
    lua_pushnumber(l, loop.value.pos);
    lua_setfield(l, -2, "pos");
    lua_pushnumber(l, loop.value.posNorm);
    lua_setfield(l, -2, "pos_norm");
    lua_pushnumber(l, loop.value.seconds);
    lua_setfield(l, -2, "seconds");
    lua_pushnumber(l, loop.value.allocSeconds);
    lua_setfield(l, -2, "alloc_seconds");
    lua_pushnumber(l, loop.value.fade);
    lua_setfield(l, -2, "fade");
    lua_pushnumber(l, loop.value.pre);
    lua_setfield(l, -2, "pre");
    lua_pushnumber(l, loop.value.preSlew);
    lua_setfield(l, -2, "pre_slew");
    lua_pushnumber(l, loop.value.rec);
    lua_setfield(l, -2, "rec");
    lua_pushnumber(l, loop.value.recSlew);
    lua_setfield(l, -2, "rec_slew");
    lua_pushnumber(l, loop.value.db);
    lua_setfield(l, -2, "db");
    lua_pushnumber(l, loop.value.dbSlew);
    lua_setfield(l, -2, "db_slew");
    lua_pushnumber(l, loop.value.pan);
    lua_setfield(l, -2, "pan");
    lua_pushnumber(l, loop.value.panSlew);
    lua_setfield(l, -2, "pan_slew");
    lua_pushnumber(l, loop.value.rvSend);
    lua_setfield(l, -2, "rv_send");
    lua_pushnumber(l, loop.value.panLfoPeriod);
    lua_setfield(l, -2, "pan_lfo_period");
    lua_pushnumber(l, loop.value.panLfoMin);
    lua_setfield(l, -2, "pan_lfo_min");
    lua_pushnumber(l, loop.value.panLfoMax);
    lua_setfield(l, -2, "pan_lfo_max");
    lua_pushboolean(l, loop.value.panLfoActive ? 1 : 0);
    lua_setfield(l, -2, "pan_lfo_active");
    lua_pushnumber(l, loop.value.dbLfoPeriod);
    lua_setfield(l, -2, "db_lfo_period");
    lua_pushnumber(l, loop.value.dbLfoMin);
    lua_setfield(l, -2, "db_lfo_min");
    lua_pushnumber(l, loop.value.dbLfoMax);
    lua_setfield(l, -2, "db_lfo_max");
    lua_pushboolean(l, loop.value.dbLfoActive ? 1 : 0);
    lua_setfield(l, -2, "db_lfo_active");
    lua_pushnumber(l, loop.value.lengthLfoPeriod);
    lua_setfield(l, -2, "length_lfo_period");
    lua_pushnumber(l, loop.value.lengthLfoMin);
    lua_setfield(l, -2, "length_lfo_min");
    lua_pushnumber(l, loop.value.lengthLfoMax);
    lua_setfield(l, -2, "length_lfo_max");
    lua_pushboolean(l, loop.value.lengthLfoActive ? 1 : 0);
    lua_setfield(l, -2, "length_lfo_active");
    lua_pushnumber(l, loop.value.startLfoPeriod);
    lua_setfield(l, -2, "start_lfo_period");
    lua_pushnumber(l, loop.value.startLfoMin);
    lua_setfield(l, -2, "start_lfo_min");
    lua_pushnumber(l, loop.value.startLfoMax);
    lua_setfield(l, -2, "start_lfo_max");
    lua_pushboolean(l, loop.value.startLfoActive ? 1 : 0);
    lua_setfield(l, -2, "start_lfo_active");
    lua_pushnumber(l, loop.value.rate);
    lua_setfield(l, -2, "rate");
    lua_pushnumber(l, loop.value.rateLfoPeriod);
    lua_setfield(l, -2, "rate_lfo_period");
    lua_pushnumber(l, loop.value.rateLfoMin);
    lua_setfield(l, -2, "rate_lfo_min");
    lua_pushnumber(l, loop.value.rateLfoMax);
    lua_setfield(l, -2, "rate_lfo_max");
    lua_pushboolean(l, loop.value.rateLfoActive ? 1 : 0);
    lua_setfield(l, -2, "rate_lfo_active");
    return 1;
  }

  pushLuaError(l, "o.get expects no args or loop_id");
  return 2;
}

int LuaHost::l_o_record(lua_State* l) {
  LuaHost* host = fromLuaUpvalue(l);
  const int loopId = static_cast<int>(luaL_checkinteger(l, 1));
  const bool on = lua_toboolean(l, 2) != 0;
  const auto status = host->hostApi_->setLoopRecording(loopId, on);
  if (!status.ok) {
    pushLuaError(l, status.error);
    return 2;
  }
  lua_pushboolean(l, 1);
  return 1;
}

int LuaHost::l_o_play(lua_State* l) {
  LuaHost* host = fromLuaUpvalue(l);
  const int loopId = static_cast<int>(luaL_checkinteger(l, 1));
  const bool on = lua_toboolean(l, 2) != 0;
  const auto status = host->hostApi_->setLoopPlaying(loopId, on);
  if (!status.ok) {
    pushLuaError(l, status.error);
    return 2;
  }
  lua_pushboolean(l, 1);
  return 1;
}

int LuaHost::l_o_jump(lua_State* l) {
  LuaHost* host = fromLuaUpvalue(l);
  const int loopId = static_cast<int>(luaL_checkinteger(l, 1));
  const double seconds = luaL_checknumber(l, 2);
  const auto status = host->hostApi_->jumpLoopSeconds(loopId, seconds);
  if (!status.ok) {
    pushLuaError(l, status.error);
    return 2;
  }
  lua_pushboolean(l, 1);
  return 1;
}

int LuaHost::l_o_jumpn(lua_State* l) {
  LuaHost* host = fromLuaUpvalue(l);
  const int loopId = static_cast<int>(luaL_checkinteger(l, 1));
  const double normalized = luaL_checknumber(l, 2);
  const auto status = host->hostApi_->jumpLoopNormalized(loopId, normalized);
  if (!status.ok) {
    pushLuaError(l, status.error);
    return 2;
  }
  lua_pushboolean(l, 1);
  return 1;
}

int LuaHost::l_o_bpm(lua_State* l) {
  LuaHost* host = fromLuaUpvalue(l);
  if (lua_gettop(l) == 0) {
    const auto result = host->hostApi_->getBpm();
    if (!result.ok) {
      pushLuaError(l, result.error);
      return 2;
    }
    lua_pushnumber(l, result.value);
    return 1;
  }

  const double bpm = luaL_checknumber(l, 1);
  const auto result = host->hostApi_->setBpm(bpm);
  if (!result.ok) {
    pushLuaError(l, result.error);
    return 2;
  }
  host->clock_.setTempo(result.value);
  lua_pushnumber(l, result.value);
  return 1;
}

int LuaHost::l_print(lua_State* l) {
  lua_getglobal(l, "__lico_host");
  auto* host = static_cast<LuaHost*>(lua_touserdata(l, -1));
  lua_pop(l, 1);

  int n = lua_gettop(l);
  std::ostringstream ss;
  for (int i = 1; i <= n; ++i) {
    size_t len = 0;
    const char* text = luaL_tolstring(l, i, &len);
    if (i > 1) {
      ss << '\t';
    }
    ss.write(text, static_cast<std::streamsize>(len));
    lua_pop(l, 1);
  }

  if (host) {
    host->emitConsole("stdout", ss.str());
  }

  return 0;
}

int LuaHost::luaTypeToKind(int type) {
  switch (type) {
    case LUA_TFUNCTION:
      return 0;
    case LUA_TTABLE:
      return 1;
    default:
      return 2;
  }
}

std::vector<CompletionItem> LuaHost::completeGlobals(const std::string& partial, int maxItems) {
  std::vector<CompletionItem> out;

  lua_pushglobaltable(L_);
  lua_pushnil(L_);
  while (lua_next(L_, -2) != 0) {
    if (lua_type(L_, -2) == LUA_TSTRING) {
      std::string key = lua_tostring(L_, -2);
      if (partial.empty() || key.rfind(partial, 0) == 0) {
        CompletionItem item;
        item.label = key;
        int kind = luaTypeToKind(lua_type(L_, -1));
        item.kind = kind == 0 ? "function" : (kind == 1 ? "module" : "variable");
        out.push_back(item);
      }
    }
    lua_pop(L_, 1);
    if (static_cast<int>(out.size()) >= maxItems) {
      break;
    }
  }
  lua_pop(L_, 1);

  std::sort(out.begin(), out.end(), [](const CompletionItem& a, const CompletionItem& b) {
    return a.label < b.label;
  });

  return out;
}

std::vector<CompletionItem> LuaHost::completeTable(const std::string& tableName,
                                                   const std::string& partial,
                                                   int maxItems) {
  std::vector<CompletionItem> out;

  lua_getglobal(L_, tableName.c_str());
  if (!lua_istable(L_, -1)) {
    lua_pop(L_, 1);
    return out;
  }

  lua_pushnil(L_);
  while (lua_next(L_, -2) != 0) {
    if (lua_type(L_, -2) == LUA_TSTRING) {
      std::string key = lua_tostring(L_, -2);
      if (partial.empty() || key.rfind(partial, 0) == 0) {
        CompletionItem item;
        item.label = key;
        int kind = luaTypeToKind(lua_type(L_, -1));
        item.kind = kind == 0 ? "function" : (kind == 1 ? "module" : "variable");
        out.push_back(item);
      }
    }
    lua_pop(L_, 1);
    if (static_cast<int>(out.size()) >= maxItems) {
      break;
    }
  }

  lua_pop(L_, 1);

  std::sort(out.begin(), out.end(), [](const CompletionItem& a, const CompletionItem& b) {
    return a.label < b.label;
  });

  return out;
}

std::vector<CompletionItem> LuaHost::complete(const CompletionRequest& req) {
  int maxItems = std::max(1, req.maxItems);
  std::string prefix = toIdentifierPrefix(req.code, req.line, req.column);

  auto sepPos = prefix.find_last_of(".:");
  if (sepPos != std::string::npos) {
    std::string tableName = prefix.substr(0, sepPos);
    std::string partial = prefix.substr(sepPos + 1);
    if (!tableName.empty()) {
      auto direct = completeTable(tableName, partial, maxItems);
      if (!direct.empty()) {
        return direct;
      }

      // Try local alias/inferred instance mapping, e.g.:
      // local lat = Lattice:new{...}
      // lat:<complete>
      const auto aliases = extractLocalAliases(codeUptoCursor(req.code, req.line, req.column));
      auto it = aliases.find(tableName);
      if (it != aliases.end()) {
        return completeTable(it->second, partial, maxItems);
      }
    }
  }

  return completeGlobals(prefix, maxItems);
}

}  // namespace lico
