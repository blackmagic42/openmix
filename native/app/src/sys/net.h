// Local HTTP server and network discovery. The interface is portable; the
// Winsock 2 implementation is in win/net.cpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace omapp::sys {

struct NetworkAdapter {
  std::string name;     // friendly name, stable in the settings
  std::string address;  // IPv4
};

// System order, without loopback. Discovery may take tens of milliseconds.
std::vector<NetworkAdapter> networkAdapters();
std::string defaultRouteAddress();  // UDP connect to 192.0.2.1: no packet is sent
std::string computerName();

struct HttpRequest {
  std::string method, target, path, query;
  std::vector<std::pair<std::string, std::string>> headers;  // lower-case names
  std::string body;
  std::string address;  // peer, without an IPv4-mapped IPv6 prefix
  bool loopback = false;
  bool http11 = true;

  std::string_view header(std::string_view name) const;
  bool hasHeader(std::string_view name) const;
};

struct HttpResponse {
  int status = 200;
  std::string body;
  std::string contentType;
  std::vector<std::pair<std::string, std::string>> headers;
  bool close = false;
};

// The request is borrowed. The reply may be copied, called once later and from
// any thread; a connection which went away is simply forgotten.
using HttpReply = std::function<void(HttpResponse)>;
using HttpHandler = std::function<void(const HttpRequest&, HttpReply)>;
using HttpBodyLimit = std::function<size_t(std::string_view method, std::string_view target)>;
using HttpReady = std::function<void(uint16_t port, const std::string& error)>;

class HttpServer {
 public:
  HttpServer();
  ~HttpServer();
  HttpServer(const HttpServer&) = delete;
  HttpServer& operator=(const HttpServer&) = delete;

  // Returns at once. ready runs on the server thread after the last bind try;
  // error is empty on success. port 0 chooses a free port (useful for tests).
  void start(int port, bool loopbackOnly, HttpHandler handler, HttpReady ready = {}, HttpBodyLimit bodyLimit = {});
  void stop();  // non-blocking sockets and a wake-up: a fraction of a second

  bool running() const;
  bool down() const;
  uint16_t port() const;
  std::string problem() const;  // EADDRINUSE, or another system error code

 private:
  struct Impl;
  std::shared_ptr<Impl> impl_;
};

}  // namespace omapp::sys
