// Web requests (owner: app). Portable interface: the Windows side is
// win/http.cpp (WinHTTP: the proxy and the certificates of the system).
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace omapp::sys {

using CancelFlag = std::shared_ptr<std::atomic<bool>>;

struct WebRequest {
  std::string method = "GET";
  std::string url;  // http(s)
  std::vector<std::pair<std::string, std::string>> headers;
  std::string body;
  double timeout = 20;               // s without an answer or without a byte
  int redirects = 5;                 // followed at most; https never goes to http
  size_t limit = size_t{64} << 20;   // bytes of the answer
  std::string file;                  // the answer goes there instead of `body` ("" = no)
  std::function<void(uint64_t done, uint64_t total)> progress;  // same thread; total 0 = unknown
  CancelFlag cancel;                 // may be null; set by any thread
};

struct WebAnswer {
  int status = 0;     // 0 = no answer: `error` says why
  std::string error;  // "timeout", "offline", "cancelled", "too-big", "disk", "bad-url", or "winhttp 12029"
  std::string url;    // after the redirections
  std::vector<std::pair<std::string, std::string>> headers;  // lower-case names
  std::string body;

  bool ok() const { return status >= 200 && status < 300 && error.empty(); }
  std::string_view header(std::string_view name) const;
};

// Waits for the network: on a worker only. A file that is not complete is removed.
WebAnswer fetch(const WebRequest& request);

// "a b&c" -> "a%20b%26c"
std::string urlEncode(std::string_view text);

}  // namespace omapp::sys
