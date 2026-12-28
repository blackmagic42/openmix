// The sign-in page of a web site, in a window of its own (owner: app). Portable
// interface: the Windows side is win/webview.cpp, on the WebView2 of the system.
// Everything here is for the interface thread, the callbacks too.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace omapp::sys {

struct WebCookie {
  std::string name, value, domain, path;
  double expires = -1;  // s since 1970, -1 = ends with the session
  bool secure = false, httpOnly = false;
};

struct WebWindowOptions {
  std::string title, url;
  std::string folder;  // of the browser itself: the session stays in memory
  int width = 520, height = 760;
  // Main page: false = not opened here. Null = everything over https.
  std::function<bool(const std::string& url)> allowed;
  std::function<void(const std::string& url)> navigated;  // a page finished loading
  std::function<void(const std::string& error)> failed;   // no WebView2 on this PC, or it stopped
  std::function<void()> closed;                           // by the user or by close(); last call, the session can still be read
  bool shown = true;                                      // false for the tests
};

class WebWindow {
 public:
  virtual ~WebWindow() = default;  // closes it, without a callback
  // Both always answer, with nothing when the browser has gone. `url` "" = every cookie of the session.
  virtual void cookies(const std::string& url, std::function<void(std::vector<WebCookie>)> done) = 0;
  virtual void clear(std::function<void()> done) = 0;  // signs out: cookies and storage
  virtual void focus() = 0;
  virtual void close() = 0;
};

// Returns at once: the page comes later, or `failed`.
std::unique_ptr<WebWindow> openWebWindow(WebWindowOptions options);
bool webViewAvailable();

}  // namespace omapp::sys
