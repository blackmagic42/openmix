#include "sys/http.h"

#include "sys/sys.h"
#include "sys/tasks.h"
#include "sys/trace.h"
#include "sys/win/win.h"

#include <winhttp.h>
#include <shlwapi.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>

namespace omapp::sys {

namespace {

using win::utf8;
using win::wide;

struct InternetHandle {
  HINTERNET value = nullptr;
  explicit InternetHandle(HINTERNET h) : value(h) {}
  InternetHandle(const InternetHandle&) = delete;
  InternetHandle& operator=(const InternetHandle&) = delete;
  ~InternetHandle() {
    if (value) WinHttpCloseHandle(value);
  }
};

// ---- session ---------------------------------------------------------------
HINTERNET session() {
  static const InternetHandle shared([]() -> HINTERNET {
    const HINTERNET h = WinHttpOpen(L"OpenMix/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
    if (!h) return nullptr;
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
    protocols |= WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
#endif
    if (!WinHttpSetOption(h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof protocols)) {
      protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
      if (!WinHttpSetOption(h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof protocols)) {
        WinHttpCloseHandle(h);
        return nullptr;
      }
    }
    return h;
  }());
  return shared.value;
}

std::string failure(DWORD code) {
  switch (code) {
    case ERROR_WINHTTP_TIMEOUT: return "timeout";
    case ERROR_WINHTTP_NAME_NOT_RESOLVED:
    case ERROR_WINHTTP_CANNOT_CONNECT:
    case ERROR_WINHTTP_CONNECTION_ERROR: return "offline";
    case ERROR_WINHTTP_INVALID_URL:
    case ERROR_WINHTTP_UNRECOGNIZED_SCHEME: return "bad-url";
    case ERROR_WINHTTP_OPERATION_CANCELLED: return "cancelled";
    default: return "winhttp " + std::to_string(code);
  }
}

struct Address {
  std::wstring host, target;
  INTERNET_PORT port = 0;
  bool secure = false;
};

bool parseAddress(const std::string& url, Address& out) {
  if (url.empty() || url.find_first_of("\r\n\\") != std::string::npos || url.find('\0') != std::string::npos) return false;
  const std::wstring w = wide(url.substr(0, url.find('#')));
  URL_COMPONENTS parts{};
  parts.dwStructSize = sizeof parts;
  parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = static_cast<DWORD>(-1);
  parts.dwUserNameLength = parts.dwPasswordLength = static_cast<DWORD>(-1);
  if (!WinHttpCrackUrl(w.c_str(), 0, 0, &parts) || !parts.dwHostNameLength || parts.dwUserNameLength || parts.dwPasswordLength) return false;
  if (parts.nScheme != INTERNET_SCHEME_HTTP && parts.nScheme != INTERNET_SCHEME_HTTPS) return false;
  out.host.assign(parts.lpszHostName, parts.dwHostNameLength);
  out.port = parts.nPort;
  out.secure = parts.nScheme == INTERNET_SCHEME_HTTPS;
  out.target = L"/";
  if (parts.dwUrlPathLength) out.target.assign(parts.lpszUrlPath, parts.dwUrlPathLength);
  if (parts.dwExtraInfoLength) out.target.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
  return true;
}

std::string resolve(const std::string& base, std::string_view location) {
  const std::wstring from = wide(base), to = wide(location);
  if (to.empty()) return {};
  std::wstring result(32768, L'\0');
  DWORD count = static_cast<DWORD>(result.size());
  if (FAILED(UrlCombineW(from.c_str(), to.c_str(), result.data(), &count, URL_DONT_ESCAPE_EXTRA_INFO))) return {};
  result.resize(count);
  return utf8(result);
}

// ---- asynchronous requests -------------------------------------------------
// WinHTTP can still use the body and the read buffer after CloseHandle returns.
// The last notification releases its own reference, independently of the worker.
struct Pending {
  std::atomic<unsigned> refs{1};
  HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  std::atomic<DWORD> error{0}, bytes{0};
  std::array<char, 32768> buffer{};
  std::string body;
  std::wstring headers;

  ~Pending() {
    if (event) CloseHandle(event);
  }
  void release() {
    if (refs.fetch_sub(1) == 1) delete this;
  }
};

void CALLBACK completed(HINTERNET, DWORD_PTR context, DWORD status, void* data, DWORD size) {
  auto* p = reinterpret_cast<Pending*>(context);
  if (!p) return;
  switch (status) {
    case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
      p->release();
      return;
    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
      p->error = static_cast<WINHTTP_ASYNC_RESULT*>(data)->dwError;
      break;
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
      p->bytes = size;
      break;
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
      break;
    default: return;
  }
  SetEvent(p->event);
}

bool cancelled(const WebRequest& request) { return request.cancel && request.cancel->load(); }

std::string waitFor(Pending& pending, const WebRequest& request, DWORD timeout) {
  const ULONGLONG startTime = GetTickCount64();
  for (;;) {
    if (cancelled(request)) return "cancelled";
    const ULONGLONG elapsed = GetTickCount64() - startTime;
    if (elapsed >= timeout) return "timeout";
    const DWORD slice = std::min<DWORD>(50, timeout - static_cast<DWORD>(elapsed));
    const DWORD state = WaitForSingleObject(pending.event, slice);
    if (state == WAIT_TIMEOUT) continue;
    if (state != WAIT_OBJECT_0) return failure(GetLastError());
    if (cancelled(request)) return "cancelled";
    const DWORD code = pending.error.load();
    return code ? failure(code) : std::string();
  }
}

bool readHeaders(HINTERNET h, WebAnswer& answer) {
  DWORD status = 0, bytes = sizeof status;
  if (!WinHttpQueryHeaders(h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &bytes, nullptr)) return false;
  bytes = 0;
  WinHttpQueryHeaders(h, WINHTTP_QUERY_RAW_HEADERS_CRLF, nullptr, nullptr, &bytes, nullptr);
  if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) return false;
  std::wstring raw(bytes / sizeof(wchar_t), L'\0');
  if (!WinHttpQueryHeaders(h, WINHTTP_QUERY_RAW_HEADERS_CRLF, nullptr, raw.data(), &bytes, nullptr)) return false;
  raw.resize(bytes / sizeof(wchar_t));
  answer.status = static_cast<int>(status);
  size_t at = raw.find(L"\r\n");
  if (at == std::wstring::npos) return true;
  at += 2;
  while (at < raw.size()) {
    const size_t end = raw.find(L"\r\n", at);
    if (end == std::wstring::npos || end == at) break;
    const std::wstring_view line(raw.data() + at, end - at);
    const size_t colon = line.find(L':');
    if (colon != std::wstring_view::npos && colon != 0) {
      std::wstring_view value = line.substr(colon + 1);
      while (!value.empty() && (value.front() == L' ' || value.front() == L'\t')) value.remove_prefix(1);
      while (!value.empty() && (value.back() == L' ' || value.back() == L'\t')) value.remove_suffix(1);
      answer.headers.emplace_back(lower(utf8(line.substr(0, colon))), utf8(value));
    }
    at = end + 2;
  }
  return true;
}

// ---- files -----------------------------------------------------------------
struct Partial {
  std::wstring name;
  HANDLE handle = INVALID_HANDLE_VALUE;
  bool owned = false;

  ~Partial() {
    if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
    if (owned) DeleteFileW(name.c_str());
  }
  bool open(const std::string& path) {
    name = wide(path) + L".part";
    handle = CreateFileW(name.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    owned = handle != INVALID_HANDLE_VALUE;
    return owned;
  }
  bool write(const char* data, DWORD size) const {
    DWORD done = 0;
    return WriteFile(handle, data, size, &done, nullptr) && done == size;
  }
  bool finish(const std::string& path) {
    if (!FlushFileBuffers(handle)) return false;
    const BOOL closed = CloseHandle(handle);
    handle = INVALID_HANDLE_VALUE;
    if (!closed || !MoveFileExW(name.c_str(), wide(path).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return false;
    owned = false;
    return true;
  }
};

}  // namespace

std::string_view WebAnswer::header(std::string_view name) const {
  const std::string key = lower(name);
  for (const auto& [field, value] : headers) {
    if (field == key) return value;
  }
  return {};
}

std::string urlEncode(std::string_view text) {
  constexpr char digits[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(text.size());
  for (char c : text) {
    const auto byte = static_cast<unsigned char>(c);
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
      out += c;
    } else {
      out += '%';
      out += digits[byte >> 4];
      out += digits[byte & 15];
    }
  }
  return out;
}

// ---- fetch -----------------------------------------------------------------
static WebAnswer fetchNow(const WebRequest& request) {
  WebAnswer answer;
  answer.url = request.url;
  const auto fail = [&answer](std::string reason) {
    answer.status = 0;
    answer.error = std::move(reason);
    answer.body.clear();
    return std::move(answer);
  };
  if (cancelled(request)) return fail("cancelled");
  Address address;
  if (!parseAddress(answer.url, address)) return fail("bad-url");
  if (request.body.size() > std::numeric_limits<DWORD>::max()) return fail("too-big");
  const double seconds = std::isfinite(request.timeout) && request.timeout > 0 ? request.timeout : 20.0;
  const DWORD timeout = static_cast<DWORD>(std::clamp(seconds * 1000.0, 1.0, 2147483647.0));
  const int ms = static_cast<int>(timeout);
  const HINTERNET shared = session();
  if (!shared) return fail(failure(GetLastError()));
  std::string method = request.method;
  bool credentials = true, sendBody = true;
  int remaining = request.redirects;
  for (;;) {
    if (cancelled(request)) return fail("cancelled");
    answer.headers.clear();
    answer.status = 0;
    const InternetHandle connection(WinHttpConnect(shared, address.host.c_str(), address.port, 0));
    if (!connection.value) return fail(failure(GetLastError()));
    const auto release = [](Pending* p) { p->release(); };
    const std::unique_ptr<Pending, decltype(release)> pending(new Pending, release);
    if (!pending->event) return fail(failure(GetLastError()));
    const DWORD flags = address.secure ? WINHTTP_FLAG_SECURE : 0;
    const InternetHandle handle(WinHttpOpenRequest(connection.value, wide(method).c_str(), address.target.c_str(), nullptr,
                                                  WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    const HINTERNET h = handle.value;
    if (!h) return fail(failure(GetLastError()));
    DWORD disable = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    DWORD decompress = WINHTTP_DECOMPRESSION_FLAG_GZIP | WINHTTP_DECOMPRESSION_FLAG_DEFLATE;
    if (!WinHttpSetOption(h, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof disable) ||
        !WinHttpSetOption(h, WINHTTP_OPTION_DECOMPRESSION, &decompress, sizeof decompress) || !WinHttpSetTimeouts(h, ms, ms, ms, ms)) {
      return fail(failure(GetLastError()));
    }
    for (const auto& [name, value] : request.headers) {
      if (name.empty() || name.find_first_of(":\r\n \t") != std::string::npos || value.find_first_of("\r\n") != std::string::npos ||
          name.find('\0') != std::string::npos || value.find('\0') != std::string::npos) return fail("bad-url");
      const std::string key = lower(name);
      if (key == "host" || key == "content-length" || key == "transfer-encoding") continue;
      if (!credentials && (key == "authorization" || key == "cookie" || key == "proxy-authorization")) continue;
      if (!sendBody && (key == "content-type" || key == "content-encoding")) continue;
      pending->headers += wide(name + ": " + value + "\r\n");
    }
    if (sendBody) pending->body = request.body;
    DWORD_PTR context = reinterpret_cast<DWORD_PTR>(pending.get());
    if (!WinHttpSetOption(h, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof context)) return fail(failure(GetLastError()));
    constexpr DWORD notifications = WINHTTP_CALLBACK_FLAG_HANDLES | WINHTTP_CALLBACK_FLAG_SENDREQUEST_COMPLETE |
                                    WINHTTP_CALLBACK_FLAG_HEADERS_AVAILABLE | WINHTTP_CALLBACK_FLAG_READ_COMPLETE | WINHTTP_CALLBACK_FLAG_REQUEST_ERROR;
    if (WinHttpSetStatusCallback(h, completed, notifications, 0) == WINHTTP_INVALID_STATUS_CALLBACK) return fail(failure(GetLastError()));
    pending->refs.fetch_add(1);
    const DWORD length = static_cast<DWORD>(pending->body.size());
    const auto* fields = pending->headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : pending->headers.c_str();
    void* payload = length ? pending->body.data() : WINHTTP_NO_REQUEST_DATA;
    if (!WinHttpSendRequest(h, fields, static_cast<DWORD>(pending->headers.size()), payload, length, length, context)) {
      return fail(failure(GetLastError()));
    }
    if (auto error = waitFor(*pending, request, timeout); !error.empty()) return fail(std::move(error));
    if (!WinHttpReceiveResponse(h, nullptr)) return fail(failure(GetLastError()));
    if (auto error = waitFor(*pending, request, timeout); !error.empty()) return fail(std::move(error));
    if (!readHeaders(h, answer)) return fail(failure(GetLastError()));

    const int status = answer.status;
    const std::string_view location = answer.header("location");
    if ((status == 301 || status == 302 || status == 303 || status == 307 || status == 308) && !location.empty() && remaining > 0) {
      const std::string next = resolve(answer.url, location);
      Address destination;
      if (!parseAddress(next, destination) || (address.secure && !destination.secure)) return fail("bad-url");
      // Once lost, credentials stay lost even if a later hop comes back.
      if (_wcsicmp(address.host.c_str(), destination.host.c_str()) != 0 || address.port != destination.port || address.secure != destination.secure) {
        credentials = false;
      }
      if (status == 303 || ((status == 301 || status == 302) && lower(method) == "post")) {
        method = "GET";
        sendBody = false;
      }
      address = std::move(destination);
      answer.url = next;
      remaining--;
      continue;
    }

    Partial partial;
    const bool toFile = !request.file.empty();
    if (toFile && !answer.ok()) return answer;
    if (toFile && !partial.open(request.file)) return fail("disk");
    uint64_t total = 0, done = 0;
    const std::string_view contentLength = answer.header("content-length");
    if (!contentLength.empty() && answer.header("content-encoding").empty()) {
      const char* end = contentLength.data() + contentLength.size();
      const auto parsed = std::from_chars(contentLength.data(), end, total);
      if (parsed.ec != std::errc{} || parsed.ptr != end) total = 0;
    }
    const bool hasBody = lower(method) != "head" && status != 204 && status != 304;
    if (hasBody && total > request.limit) return fail("too-big");
    while (hasBody) {
      if (cancelled(request)) return fail("cancelled");
      if (!WinHttpReadData(h, pending->buffer.data(), static_cast<DWORD>(pending->buffer.size()), nullptr)) return fail(failure(GetLastError()));
      if (auto error = waitFor(*pending, request, timeout); !error.empty()) return fail(std::move(error));
      const DWORD count = pending->bytes.load();
      if (!count) break;
      if (count > request.limit - done) return fail("too-big");
      if (toFile) {
        if (!partial.write(pending->buffer.data(), count)) return fail("disk");
      } else {
        answer.body.append(pending->buffer.data(), count);
      }
      done += count;
      if (request.progress) request.progress(done, total);
    }
    if (cancelled(request)) return fail("cancelled");
    if (hasBody && total && done != total) return fail("offline");
    if (toFile && !partial.finish(request.file)) return fail("disk");
    return answer;
  }
}

WebAnswer fetch(const WebRequest& request) {
  if (!traced(Trace::Cloud)) return fetchNow(request);
  const double from = unixTime();
  WebAnswer answer = fetchNow(request);
  // The host only: the rest of an address may be a key.
  Address address;
  const std::string host = parseAddress(request.url, address) ? win::utf8(address.host) : "?";
  const std::string size = request.file.empty() ? std::to_string(answer.body.size()) + " bytes" : "to a file";
  traceLine(Trace::Cloud, format("%s %s -> %d %s, %s, %.0f ms", request.method.c_str(), host.c_str(), answer.status, answer.error.c_str(), size.c_str(), (unixTime() - from) * 1000));
  return answer;
}

}  // namespace omapp::sys
