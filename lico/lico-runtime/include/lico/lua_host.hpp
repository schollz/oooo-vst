#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "lico/clock_scheduler.hpp"
#include "lico/metro_scheduler.hpp"
#include "lico/protocol.hpp"
#include "lico/runtime_host_api.hpp"

struct lua_State;

namespace lico {

struct ExecResult {
  bool ok = false;
  std::string message;
  std::string traceback;
};

class LuaHost {
 public:
  using ConsoleSink = std::function<void(const std::string& stream, const std::string& text)>;
  using ErrorSink = std::function<void(const std::string& text)>;

  explicit LuaHost(std::unique_ptr<RuntimeHostApi> hostApi = nullptr);
  ~LuaHost();

  LuaHost(const LuaHost&) = delete;
  LuaHost& operator=(const LuaHost&) = delete;

  void setConsoleSink(ConsoleSink sink);
  void setErrorSink(ErrorSink sink);

  ExecResult runString(const std::string& code, const std::string& chunkName);
  void reset();

  void pollSchedulers();

  std::vector<CompletionItem> complete(const CompletionRequest& req);

 private:
  void initLua();
  void closeLua();
  void registerBindings();
  void loadBuiltinLua();

  void emitConsole(const std::string& stream, const std::string& text) const;
  void emitError(const std::string& text) const;

  bool callClockResume(int coroId, double value);
  bool callMetroTick(int indexOneBased, int stageOneBased);
  bool callClockTransport(const char* funcName);

  static LuaHost* fromLuaUpvalue(lua_State* l);

  static int l_clock_schedule_sleep(lua_State* l);
  static int l_clock_schedule_sync(lua_State* l);
  static int l_clock_cancel(lua_State* l);
  static int l_clock_set_source(lua_State* l);
  static int l_clock_get_beats(lua_State* l);
  static int l_clock_get_tempo(lua_State* l);
  static int l_clock_internal_set_tempo(lua_State* l);
  static int l_clock_internal_start(lua_State* l);
  static int l_clock_internal_stop(lua_State* l);

  static int l_metro_start(lua_State* l);
  static int l_metro_stop(lua_State* l);
  static int l_metro_clear(lua_State* l);
  static int l_o_create(lua_State* l);
  static int l_o_duplicate(lua_State* l);
  static int l_o_delete(lua_State* l);
  static int l_o_clear(lua_State* l);
  static int l_o_list(lua_State* l);
  static int l_o_set(lua_State* l);
  static int l_o_get(lua_State* l);
  static int l_o_record(lua_State* l);
  static int l_o_play(lua_State* l);
  static int l_o_jump(lua_State* l);
  static int l_o_jumpn(lua_State* l);
  static int l_o_bpm(lua_State* l);

  static int l_print(lua_State* l);

  static int luaTypeToKind(int type);
  std::vector<CompletionItem> completeGlobals(const std::string& partial, int maxItems);
  std::vector<CompletionItem> completeTable(const std::string& tableName, const std::string& partial,
                                            int maxItems);

  lua_State* L_;
  ClockScheduler clock_;
  MetroScheduler metro_;
  std::unique_ptr<RuntimeHostApi> hostApi_;
  ConsoleSink consoleSink_;
  ErrorSink errorSink_;
};

}  // namespace lico
