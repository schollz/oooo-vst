#include "lico/runtime.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <websocketpp/config/asio_no_tls.hpp>
#include <websocketpp/server.hpp>

#include "lico/lua_host.hpp"
#include "lico/protocol.hpp"
#include "lico/web_assets.hpp"

namespace lico {

RuntimeStartError::RuntimeStartError(RuntimeStartErrorCode code, std::string message)
    : std::runtime_error(std::move(message)), code_(code) {}

RuntimeStartErrorCode RuntimeStartError::code() const noexcept {
  return code_;
}

bool RuntimeStartError::isAddressInUse() const noexcept {
  return code_ == RuntimeStartErrorCode::AddressInUse;
}

namespace {

bool isAddressInUseErrorCode(const websocketpp::lib::error_code& ec) {
  if (!ec) {
    return false;
  }

  if (ec == std::make_error_code(std::errc::address_in_use)) {
    return true;
  }

  using AsioError = websocketpp::lib::asio::error::basic_errors;
  return ec == websocketpp::lib::asio::error::make_error_code(AsioError::address_in_use);
}

RuntimeStartError makeRuntimeStartError(const websocketpp::lib::error_code& ec,
                                        const char* stage) {
  const RuntimeStartErrorCode code = isAddressInUseErrorCode(ec)
      ? RuntimeStartErrorCode::AddressInUse
      : RuntimeStartErrorCode::Unknown;
  return RuntimeStartError(
      code,
      std::string("runtime start failed during ") + stage + ": " + ec.message());
}

}  // namespace

struct RuntimeServer::Impl {
  using WsServer = websocketpp::server<websocketpp::config::asio>;
  using ConnectionHandle = websocketpp::connection_hdl;

  struct IncomingMessage {
    ConnectionHandle hdl;
    std::string payload;
  };

  WsServer ws;
  std::thread wsThread;
  std::thread workerThread;

  std::mutex queueMutex;
  std::condition_variable queueCv;
  std::queue<IncomingMessage> queue;

  std::mutex connectionsMutex;
  std::vector<ConnectionHandle> connections;

  std::atomic<bool> running{false};
  LuaHost lua;

  explicit Impl(RuntimeServerOptions options) : lua(std::move(options.hostApi)) {}

  void onOpen(ConnectionHandle hdl) {
    std::lock_guard<std::mutex> lock(connectionsMutex);
    connections.push_back(hdl);
  }

  void onClose(ConnectionHandle hdl) {
    std::lock_guard<std::mutex> lock(connectionsMutex);
    auto sameHandle = [](const ConnectionHandle& a, const ConnectionHandle& b) {
      return !a.owner_before(b) && !b.owner_before(a);
    };
    connections.erase(std::remove_if(connections.begin(), connections.end(), [&](const auto& x) {
                        return sameHandle(x, hdl);
                      }),
                      connections.end());
  }

  void onMessage(ConnectionHandle hdl, WsServer::message_ptr msg) {
    {
      std::lock_guard<std::mutex> lock(queueMutex);
      queue.push(IncomingMessage{hdl, msg->get_payload()});
    }
    queueCv.notify_one();
  }

  void onHttp(ConnectionHandle hdl) {
    websocketpp::lib::error_code ec;
    auto con = ws.get_con_from_hdl(hdl, ec);
    if (ec || !con) {
      return;
    }

    const auto replyText = [&](websocketpp::http::status_code::value status,
                               const char* contentType,
                               const std::string& body) {
      con->set_status(status);
      con->replace_header("Content-Type", contentType);
      con->set_body(body);
    };

    if (!hasEmbeddedWebAssets()) {
      replyText(websocketpp::http::status_code::service_unavailable,
                "text/plain; charset=utf-8",
                "lico-web assets are not embedded. Run `make build` in lico/.");
      return;
    }

    const std::string resource = con->get_resource().empty() ? "/" : con->get_resource();
    const WebAsset* asset = findEmbeddedWebAsset(resource);
    if (asset == nullptr) {
      replyText(websocketpp::http::status_code::not_found,
                "text/plain; charset=utf-8",
                "not found");
      return;
    }

    con->set_status(websocketpp::http::status_code::ok);
    con->replace_header("Content-Type", std::string(asset->contentType));
    if (asset->contentType.find("text/html") != std::string_view::npos) {
      con->replace_header("Cache-Control", "no-cache");
    } else {
      con->replace_header("Cache-Control", "public, max-age=604800, immutable");
    }
    con->set_body(
        std::string(reinterpret_cast<const char*>(asset->data), static_cast<std::size_t>(asset->size)));
  }

  void sendJson(ConnectionHandle hdl, const Json& payload) {
    const std::string text = payload.dump();
    ws.get_io_service().post([this, hdl, text]() {
      websocketpp::lib::error_code ec;
      ws.send(hdl, text, websocketpp::frame::opcode::text, ec);
    });
  }

  void broadcastJson(const Json& payload) {
    std::vector<ConnectionHandle> conns;
    {
      std::lock_guard<std::mutex> lock(connectionsMutex);
      conns = connections;
    }
    for (const auto& h : conns) {
      sendJson(h, payload);
    }
  }

  void onLuaConsole(const std::string& stream, const std::string& text) {
    Json out = {
        {"type", "console"},
        {"stream", stream},
        {"text", text},
        {"source", "lua"},
        {"ts", std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch())
                   .count()},
    };
    broadcastJson(out);
  }

  void onLuaError(const std::string& text) {
    Json out = {
        {"type", "error"},
        {"ok", false},
        {"message", text},
    };
    broadcastJson(out);
  }

  void processMessage(const IncomingMessage& msg) {
    Json incoming;
    try {
      incoming = Json::parse(msg.payload);
    } catch (const std::exception& e) {
      sendJson(msg.hdl, makeError(std::string("invalid json: ") + e.what()));
      return;
    }

    const std::string type = incoming.value("type", "");

    try {
      if (type == "hello") {
        Json ack = {
            {"type", "hello_ack"},
            {"protocolVersion", incoming.value("protocolVersion", "1")},
            {"runtimeVersion", "0.1.0"},
            {"capabilities", Json::array({"run_segment", "run_file", "reset_vm", "completion",
                                           "clock", "metro"})},
        };
        sendJson(msg.hdl, ack);
        return;
      }

      if (type == "ping") {
        Json pong = {
            {"type", "pong"},
            {"requestId", incoming.value("requestId", "")},
            {"ts", incoming.value("ts", 0)},
        };
        sendJson(msg.hdl, pong);
        return;
      }

      if (type == "run_segment" || type == "run_file") {
        std::string requestId = requireString(incoming, "requestId");
        std::string code = requireString(incoming, "code");
        std::string filename = incoming.value("filename", type);

        sendJson(msg.hdl,
                 Json{{"type", "status"}, {"requestId", requestId}, {"state", "running"}});

        ExecResult result = lua.runString(code, filename.empty() ? type : filename);
        if (!result.ok) {
          Json err = makeError(result.message, requestId);
          if (!result.traceback.empty()) {
            err["traceback"] = result.traceback;
          }
          sendJson(msg.hdl, err);
        } else {
          sendJson(msg.hdl, makeResult(requestId));
        }

        sendJson(msg.hdl,
                 Json{{"type", "status"}, {"requestId", requestId}, {"state", "idle"}});
        return;
      }

      if (type == "reset_vm") {
        std::string requestId = requireString(incoming, "requestId");
        sendJson(msg.hdl,
                 Json{{"type", "status"}, {"requestId", requestId}, {"state", "resetting"}});
        lua.reset();
        sendJson(msg.hdl, makeResult(requestId));
        sendJson(msg.hdl,
                 Json{{"type", "status"}, {"requestId", requestId}, {"state", "idle"}});
        return;
      }

      if (type == "completion_request") {
        CompletionRequest req;
        req.requestId = requireString(incoming, "requestId");
        req.code = requireString(incoming, "code");
        req.filename = incoming.value("filename", "");
        req.maxItems = incoming.value("maxItems", 64);
        if (incoming.contains("cursor") && incoming.at("cursor").is_object()) {
          req.line = incoming["cursor"].value("line", 1);
          req.column = incoming["cursor"].value("column", 1);
        }

        auto items = lua.complete(req);
        Json out = {
            {"type", "completion_response"},
            {"requestId", req.requestId},
            {"items", Json::array()},
        };
        for (const auto& item : items) {
          Json j = {{"label", item.label}, {"kind", item.kind}};
          if (!item.detail.empty()) {
            j["detail"] = item.detail;
          }
          if (!item.insertText.empty()) {
            j["insertText"] = item.insertText;
          }
          out["items"].push_back(j);
        }
        sendJson(msg.hdl, out);
        return;
      }

      sendJson(msg.hdl, makeError("unknown command type", incoming.value("requestId", "")));
    } catch (const std::exception& e) {
      sendJson(msg.hdl, makeError(e.what(), incoming.value("requestId", "")));
    }
  }

  void workerLoop() {
    while (running) {
      IncomingMessage message;
      bool hasMessage = false;

      {
        std::unique_lock<std::mutex> lock(queueMutex);
        if (queue.empty()) {
          queueCv.wait_for(lock, std::chrono::milliseconds(2));
        }
        if (!queue.empty()) {
          message = queue.front();
          queue.pop();
          hasMessage = true;
        }
      }

      if (hasMessage) {
        processMessage(message);
      }

      lua.pollSchedulers();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  void start(const std::string& host, int port) {
    if (running) {
      return;
    }
    if (host != "127.0.0.1" && host != "localhost") {
      throw std::runtime_error("runtime must bind on loopback only");
    }

    running = true;

    lua.setConsoleSink([this](const std::string& stream, const std::string& text) {
      onLuaConsole(stream, text);
    });
    lua.setErrorSink([this](const std::string& text) { onLuaError(text); });

    ws.clear_access_channels(websocketpp::log::alevel::all);
    ws.clear_error_channels(websocketpp::log::elevel::all);
    ws.init_asio();
    ws.set_reuse_addr(true);

    ws.set_open_handler([this](ConnectionHandle hdl) { onOpen(hdl); });
    ws.set_close_handler([this](ConnectionHandle hdl) { onClose(hdl); });
    ws.set_message_handler(
        [this](ConnectionHandle hdl, WsServer::message_ptr msg) { onMessage(hdl, msg); });
    ws.set_http_handler([this](ConnectionHandle hdl) { onHttp(hdl); });

    websocketpp::lib::error_code ec;
    ws.listen(
        websocketpp::lib::asio::ip::address::from_string("127.0.0.1"),
        static_cast<std::uint16_t>(port),
        ec);
    if (ec) {
      running = false;
      throw makeRuntimeStartError(ec, "listen");
    }

    ws.start_accept(ec);
    if (ec) {
      running = false;
      websocketpp::lib::error_code ignore;
      ws.stop_listening(ignore);
      ws.stop();
      throw makeRuntimeStartError(ec, "start_accept");
    }

    wsThread = std::thread([this]() { ws.run(); });
    workerThread = std::thread([this]() { workerLoop(); });
  }

  void stop() {
    if (!running) {
      return;
    }

    running = false;
    queueCv.notify_all();

    websocketpp::lib::error_code ec;
    ws.stop_listening(ec);

    {
      std::lock_guard<std::mutex> lock(connectionsMutex);
      for (const auto& h : connections) {
        ws.close(h, websocketpp::close::status::going_away, "shutdown", ec);
      }
      connections.clear();
    }

    ws.stop();

    if (wsThread.joinable()) {
      wsThread.join();
    }
    if (workerThread.joinable()) {
      workerThread.join();
    }
  }
};

RuntimeServer::RuntimeServer(RuntimeServerOptions options)
    : impl_(std::make_unique<Impl>(std::move(options))) {}

RuntimeServer::~RuntimeServer() {
  stop();
}

void RuntimeServer::start(const std::string& host, int port) {
  impl_->start(host, port);
}

void RuntimeServer::stop() {
  if (impl_) {
    impl_->stop();
  }
}

}  // namespace lico
