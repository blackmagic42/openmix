// Winsock 2 HTTP/1.1 server and network discovery. One poll thread owns every
// socket; replies from other threads only cross the loopback wake-up socket.
#include "sys/net.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cctype>
#include <cstring>
#include <limits>
#include <list>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "sys/win/win.h"

namespace omapp::sys {
namespace {

constexpr size_t kHeadMax = 16 * 1024;
constexpr size_t kConnectionMax = 256;
constexpr size_t kPerAddressMax = 24;
constexpr double kRequestSeconds = 15;

double steadySeconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string lower(std::string_view text) {
  std::string out(text);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

std::string_view trimmed(std::string_view text) {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
  return text;
}

bool nonBlocking(SOCKET s) {
  u_long on = 1;
  return ioctlsocket(s, FIONBIO, &on) == 0;
}

void closeSocket(SOCKET& s) {
  if (s == INVALID_SOCKET) return;
  closesocket(s);
  s = INVALID_SOCKET;
}

std::string socketError(int error) {
  if (error == WSAEADDRINUSE) return "EADDRINUSE";
  if (error == WSAEACCES) return "EACCES";
  if (error == WSAEADDRNOTAVAIL) return "EADDRNOTAVAIL";
  return "WSA" + std::to_string(error);
}

const char* reason(int status) {
  switch (status) {
    case 200: return "OK";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 411: return "Length Required";
    case 413: return "Content Too Large";
    case 429: return "Too Many Requests";
    case 431: return "Request Header Fields Too Large";
    case 500: return "Internal Server Error";
    case 503: return "Service Unavailable";
    default: return "Response";
  }
}

struct Connection {
  SOCKET socket = INVALID_SOCKET;
  uint64_t id = 0, sequence = 0;
  std::string address;
  bool loopback = false;
  std::string input, output;
  bool waiting = false, closeAfter = false, keepAlive = true;
  size_t contentLength = 0;
  double deadline = 0, activity = 0;
};

struct PendingReply {
  uint64_t connection = 0, sequence = 0;
  HttpResponse response;
};

}  // namespace

struct HttpServer::Impl : std::enable_shared_from_this<HttpServer::Impl> {
  std::thread thread;
  std::atomic<bool> stopping{false}, running{false}, failed{false};
  std::atomic<uint16_t> boundPort{0};
  mutable std::mutex stateMutex;
  std::string error;
  std::condition_variable retryCv;
  std::mutex retryMutex;

  HttpHandler handler;
  HttpBodyLimit bodyLimit;
  HttpReady ready;
  int requestedPort = 0;
  bool loopbackOnly = false;

  SOCKET listen4 = INVALID_SOCKET, listen6 = INVALID_SOCKET;
  SOCKET wakeRead = INVALID_SOCKET, wakeWrite = INVALID_SOCKET;
  sockaddr_in wakeAddress{};
  std::mutex wakeMutex;
  std::mutex replyMutex;
  std::vector<PendingReply> replies;
  std::list<Connection> connections;
  uint64_t nextConnection = 1;

  void wake() {
    std::lock_guard lock(wakeMutex);
    if (wakeWrite == INVALID_SOCKET) return;
    const char byte = 1;
    sendto(wakeWrite, &byte, 1, 0, reinterpret_cast<const sockaddr*>(&wakeAddress), static_cast<int>(sizeof wakeAddress));
  }

  void stop() {
    const bool was = stopping.exchange(true);
    if (!was) {
      retryCv.notify_all();
      wake();
    }
    if (thread.joinable() && thread.get_id() != std::this_thread::get_id()) thread.join();
  }

  void finish(const std::string& why) {
    {
      std::lock_guard lock(stateMutex);
      error = why;
    }
    failed.store(!why.empty());
    running.store(why.empty());
    if (ready) ready(why.empty() ? boundPort.load() : 0, why);
  }

  bool makeWake() {
    wakeRead = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    wakeWrite = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (wakeRead == INVALID_SOCKET || wakeWrite == INVALID_SOCKET) return false;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    if (bind(wakeRead, reinterpret_cast<const sockaddr*>(&address), static_cast<int>(sizeof address)) == SOCKET_ERROR) return false;
    int length = static_cast<int>(sizeof wakeAddress);
    if (getsockname(wakeRead, reinterpret_cast<sockaddr*>(&wakeAddress), &length) == SOCKET_ERROR) return false;
    return nonBlocking(wakeRead) && nonBlocking(wakeWrite);
  }

  bool listenOnce(int port, int& lastError) {
    closeSocket(listen4);
    listen4 = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listen4 == INVALID_SOCKET) {
      lastError = WSAGetLastError();
      return false;
    }
    const BOOL exclusive = TRUE;
    setsockopt(listen4, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), static_cast<int>(sizeof exclusive));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(loopbackOnly ? INADDR_LOOPBACK : INADDR_ANY);
    address.sin_port = htons(static_cast<u_short>(port));
    if (bind(listen4, reinterpret_cast<const sockaddr*>(&address), static_cast<int>(sizeof address)) == SOCKET_ERROR ||
        listen(listen4, SOMAXCONN) == SOCKET_ERROR) {
      lastError = WSAGetLastError();
      closeSocket(listen4);
      return false;
    }
    if (!nonBlocking(listen4)) {
      lastError = WSAGetLastError();
      closeSocket(listen4);
      return false;
    }
    int length = static_cast<int>(sizeof address);
    if (getsockname(listen4, reinterpret_cast<sockaddr*>(&address), &length) == SOCKET_ERROR) {
      lastError = WSAGetLastError();
      closeSocket(listen4);
      return false;
    }
    boundPort.store(ntohs(address.sin_port));
    return true;
  }

  void listenLoopback6() {
    listen6 = socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
    if (listen6 == INVALID_SOCKET) return;
    const BOOL exclusive = TRUE, only = TRUE;
    setsockopt(listen6, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), static_cast<int>(sizeof exclusive));
    setsockopt(listen6, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char*>(&only), static_cast<int>(sizeof only));
    sockaddr_in6 address{};
    address.sin6_family = AF_INET6;
    address.sin6_addr = in6addr_loopback;
    address.sin6_port = htons(boundPort.load());
    if (bind(listen6, reinterpret_cast<const sockaddr*>(&address), static_cast<int>(sizeof address)) == SOCKET_ERROR ||
        listen(listen6, SOMAXCONN) == SOCKET_ERROR || !nonBlocking(listen6)) {
      closeSocket(listen6);  // IPv6 may be turned off; 127.0.0.1 still works
    }
  }

  bool openListeners() {
    int lastError = 0;
    for (int attempt = 0; attempt < 3; attempt++) {
      if (listenOnce(requestedPort, lastError)) {
        listenLoopback6();
        return true;
      }
      if (lastError != WSAEADDRINUSE || attempt == 2 || stopping) break;
      std::unique_lock lock(retryMutex);
      retryCv.wait_for(lock, std::chrono::milliseconds(1500), [&] { return stopping.load(); });
    }
    finish(socketError(lastError));
    return false;
  }

  static std::string peerName(const sockaddr_storage& address, bool& loopback) {
    char text[INET6_ADDRSTRLEN] = {};
    const void* raw = nullptr;
    if (address.ss_family == AF_INET) {
      const auto* const a = reinterpret_cast<const sockaddr_in*>(&address);
      raw = &a->sin_addr;
      const uint32_t host = ntohl(a->sin_addr.s_addr);
      loopback = (host >> 24) == 127;
    } else if (address.ss_family == AF_INET6) {
      const auto* const a = reinterpret_cast<const sockaddr_in6*>(&address);
      raw = &a->sin6_addr;
      loopback = IN6_IS_ADDR_LOOPBACK(&a->sin6_addr) != 0;
    }
    if (!raw || !inet_ntop(address.ss_family, raw, text, static_cast<DWORD>(sizeof text))) return {};
    std::string out = lower(text);
    if (out.rfind("::ffff:", 0) == 0) out.erase(0, 7);
    return out;
  }

  Connection* oldestIdle(const std::string* address) {
    Connection* oldest = nullptr;
    for (Connection& c : connections) {
      if (address && c.address != *address) continue;
      if (c.waiting || c.closeAfter || !c.input.empty() || !c.output.empty()) continue;
      if (!oldest || c.activity < oldest->activity) oldest = &c;
    }
    return oldest;
  }

  void accept(SOCKET listener) {
    for (;;) {
      sockaddr_storage peer{};
      int length = static_cast<int>(sizeof peer);
      const SOCKET s = ::accept(listener, reinterpret_cast<sockaddr*>(&peer), &length);
      if (s == INVALID_SOCKET) return;
      bool loopback = false;
      const std::string address = peerName(peer, loopback);
      size_t same = 0;
      for (const Connection& c : connections) same += c.address == address ? 1 : 0;
      if (same >= kPerAddressMax) {
        Connection* evict = oldestIdle(&address);
        if (!evict) {
          closesocket(s);
          continue;
        }
        const uint64_t id = evict->id;
        closeSocket(evict->socket);
        connections.remove_if([&](const Connection& c) { return c.id == id; });
      }
      if (connections.size() >= kConnectionMax) {
        Connection* evict = oldestIdle(nullptr);
        if (!evict) {
          closesocket(s);
          continue;
        }
        const uint64_t id = evict->id;
        closeSocket(evict->socket);
        connections.remove_if([&](const Connection& c) { return c.id == id; });
      }
      const BOOL delay = TRUE;
      setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&delay), static_cast<int>(sizeof delay));
      if (!nonBlocking(s)) {
        closesocket(s);
        continue;
      }
      Connection c;
      c.socket = s;
      c.id = nextConnection++;
      c.address = address;
      c.loopback = loopback;
      c.deadline = c.activity = steadySeconds();
      connections.push_back(std::move(c));
    }
  }

  void appendResponse(Connection& c, HttpResponse response) {
    if (response.close) c.closeAfter = true;
    if (!c.keepAlive) c.closeAfter = true;
    std::string head = "HTTP/1.1 " + std::to_string(response.status) + " " + reason(response.status) + "\r\n";
    if (!response.contentType.empty()) head += "Content-Type: " + response.contentType + "\r\n";
    head += "Content-Length: " + std::to_string(response.body.size()) + "\r\n";
    head += std::string("Connection: ") + (c.closeAfter ? "close" : "keep-alive") + "\r\n";
    for (const auto& [name, value] : response.headers) head += name + ": " + value + "\r\n";
    head += "\r\n";
    c.output += head;
    c.output += response.body;
    c.waiting = false;
    c.deadline = c.activity = steadySeconds();
  }

  void immediate(Connection& c, int status) {
    HttpResponse response;
    response.status = status;
    response.contentType = "text/plain; charset=utf-8";
    response.close = true;
    appendResponse(c, std::move(response));
  }

  static bool contentLength(std::string_view text, size_t& out) {
    if (text.empty()) return false;
    size_t value = 0;
    for (const char c : text) {
      if (c < '0' || c > '9') return false;
      const size_t digit = static_cast<size_t>(c - '0');
      if (value > ((std::numeric_limits<size_t>::max)() - digit) / 10) return false;
      value = value * 10 + digit;
    }
    out = value;
    return true;
  }

  static bool parseHead(Connection& c, std::string_view head, HttpRequest& request, size_t& length) {
    const size_t lineEnd = head.find("\r\n");
    if (lineEnd == std::string_view::npos) return false;
    const std::string_view line = head.substr(0, lineEnd);
    const size_t first = line.find(' '), second = line.rfind(' ');
    if (first == std::string_view::npos || second == first) return false;
    request.method = std::string(line.substr(0, first));
    request.target = std::string(line.substr(first + 1, second - first - 1));
    const std::string_view protocol = line.substr(second + 1);
    if (request.method.empty() || request.target.empty() || (protocol != "HTTP/1.1" && protocol != "HTTP/1.0")) return false;
    request.http11 = protocol == "HTTP/1.1";
    const size_t question = request.target.find('?');
    request.path = request.target.substr(0, question);
    request.query = question == std::string::npos ? std::string() : request.target.substr(question + 1);
    size_t at = lineEnd + 2;
    while (at < head.size()) {
      const size_t end = head.find("\r\n", at);
      if (end == std::string_view::npos || end == at) break;
      const std::string_view row = head.substr(at, end - at);
      const size_t colon = row.find(':');
      if (colon == std::string_view::npos || colon == 0) return false;
      std::string name = lower(trimmed(row.substr(0, colon)));
      if (name.empty()) return false;
      for (const char letter : name) {
        if (letter <= 32 || letter == 127 || letter == ':') return false;
      }
      const std::string value(trimmed(row.substr(colon + 1)));
      if ((name == "content-length" || name == "host" || name == "origin" || name == "transfer-encoding") && request.hasHeader(name)) return false;
      request.headers.emplace_back(std::move(name), value);
      at = end + 2;
    }
    length = 0;
    if (request.hasHeader("content-length") && !contentLength(trimmed(request.header("content-length")), length)) return false;
    const std::string connection = lower(request.header("connection"));
    c.keepAlive = request.http11 ? connection.find("close") == std::string::npos : connection.find("keep-alive") != std::string::npos;
    return true;
  }

  HttpReply replyFor(uint64_t connection, uint64_t sequence) {
    auto once = std::make_shared<std::atomic<bool>>(false);
    std::weak_ptr<Impl> weak = shared_from_this();
    return [weak, once, connection, sequence](HttpResponse response) mutable {
      if (once->exchange(true)) return;
      const std::shared_ptr<Impl> self = weak.lock();
      if (!self || self->stopping) return;
      {
        std::lock_guard lock(self->replyMutex);
        self->replies.push_back({connection, sequence, std::move(response)});
      }
      self->wake();
    };
  }

  void process(Connection& c) {
    while (!c.waiting && !c.closeAfter) {
      const size_t end = c.input.find("\r\n\r\n");
      if (end == std::string::npos) {
        if (c.input.size() > kHeadMax) immediate(c, 431);
        return;
      }
      if (end + 4 > kHeadMax) {
        immediate(c, 431);
        return;
      }
      HttpRequest request;
      size_t length = 0;
      if (!parseHead(c, std::string_view(c.input).substr(0, end + 2), request, length)) {
        immediate(c, 400);
        return;
      }
      if (request.hasHeader("transfer-encoding")) {
        immediate(c, 411);
        return;
      }
      size_t limit = size_t{64} * 1024;
      if (bodyLimit) {
        try {
          limit = bodyLimit(request.method, request.target);
        } catch (...) {
          immediate(c, 500);
          return;
        }
      }
      if (length > limit) {
        immediate(c, 413);  // decided from the head, before the body is consumed
        return;
      }
      if (length > c.input.size() - (end + 4)) return;  // keep the head with its partial body
      c.input.erase(0, end + 4);
      request.body.assign(c.input, 0, length);
      c.input.erase(0, length);
      request.address = c.address;
      request.loopback = c.loopback;
      c.waiting = true;
      const uint64_t sequence = ++c.sequence;
      HttpReply reply = replyFor(c.id, sequence);
      try {
        handler(request, std::move(reply));
      } catch (...) {
        replyFor(c.id, sequence)([] {
          HttpResponse response;
          response.status = 500;
          return response;
        }());
      }
    }
  }

  void read(Connection& c) {
    char bytes[16384];
    for (;;) {
      const int n = recv(c.socket, bytes, static_cast<int>(sizeof bytes), 0);
      if (n > 0) {
        c.input.append(bytes, static_cast<size_t>(n));
        c.activity = steadySeconds();
        if (c.input.size() > 1024 * 1024) {
          c.closeAfter = true;
          return;
        }
        continue;
      }
      if (n == 0) {
        c.closeAfter = true;
        c.output.clear();
        return;
      }
      const int code = WSAGetLastError();
      if (code == WSAEWOULDBLOCK) break;
      if (code == WSAECONNRESET || code == WSAECONNABORTED || code == WSAETIMEDOUT) {
        c.closeAfter = true;
        c.output.clear();
        return;
      }
      break;
    }
    process(c);
  }

  void write(Connection& c) {
    while (!c.output.empty()) {
      const size_t amount = std::min<size_t>(c.output.size(), 16384);
      const int n = send(c.socket, c.output.data(), static_cast<int>(amount), 0);
      if (n > 0) {
        c.output.erase(0, static_cast<size_t>(n));
        c.activity = steadySeconds();
        continue;
      }
      if (n == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) return;
      c.closeAfter = true;
      c.output.clear();
      return;
    }
  }

  void drainReplies() {
    std::vector<PendingReply> pending;
    {
      std::lock_guard lock(replyMutex);
      pending.swap(replies);
    }
    for (PendingReply& p : pending) {
      const auto it = std::find_if(connections.begin(), connections.end(), [&](const Connection& c) { return c.id == p.connection; });
      if (it == connections.end() || !it->waiting || it->sequence != p.sequence) continue;
      appendResponse(*it, std::move(p.response));
      process(*it);  // a pipelined request may already be whole
    }
  }

  void run() {
    std::string broken;
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
      finish("WSASTARTUP");
      return;
    }
    if (!makeWake()) {
      finish(socketError(WSAGetLastError()));
      WSACleanup();
      return;
    }
    if (!openListeners()) {
      std::lock_guard lock(wakeMutex);
      closeSocket(wakeRead);
      closeSocket(wakeWrite);
      WSACleanup();
      return;
    }
    finish({});

    while (!stopping) {
      drainReplies();
      std::vector<WSAPOLLFD> polls;
      polls.push_back({wakeRead, POLLIN, 0});
      polls.push_back({listen4, POLLIN, 0});
      if (listen6 != INVALID_SOCKET) polls.push_back({listen6, POLLIN, 0});
      std::vector<SOCKET> sockets;
      for (const Connection& c : connections) {
        polls.push_back({c.socket, static_cast<SHORT>(POLLIN | (c.output.empty() ? 0 : POLLOUT)), 0});
        sockets.push_back(c.socket);
      }
      const int changed = WSAPoll(polls.data(), static_cast<ULONG>(polls.size()), 200);
      if (stopping) break;
      if (changed == SOCKET_ERROR) {
        const int code = WSAGetLastError();
        if (code == WSAEINTR) continue;
        broken = "WSAPoll " + std::to_string(code);
        break;
      }
      size_t index = 0;
      if (polls[index++].revents & POLLIN) {
        char bytes[64];
        while (recv(wakeRead, bytes, static_cast<int>(sizeof bytes), 0) > 0) {}
      }
      if (polls[index++].revents & POLLIN) accept(listen4);
      if (listen6 != INVALID_SOCKET && (polls[index++].revents & POLLIN)) accept(listen6);
      for (const SOCKET socket : sockets) {
        const short events = polls[index++].revents;
        const auto it = std::find_if(connections.begin(), connections.end(), [&](const Connection& c) { return c.socket == socket; });
        if (it == connections.end()) continue;
        if (events & (POLLERR | POLLHUP | POLLNVAL)) {
          it->closeAfter = true;
          it->output.clear();
          continue;
        }
        if (events & POLLIN) read(*it);
        if (events & POLLOUT) write(*it);
      }
      drainReplies();
      const double now = steadySeconds();
      for (auto it = connections.begin(); it != connections.end();) {
        const bool finished = it->closeAfter && it->output.empty();
        if ((!it->waiting && now - it->deadline > kRequestSeconds) || finished) {
          closeSocket(it->socket);
          it = connections.erase(it);
        } else {
          ++it;
        }
      }
    }

    for (Connection& c : connections) closeSocket(c.socket);
    connections.clear();
    closeSocket(listen4);
    closeSocket(listen6);
    {
      std::lock_guard lock(wakeMutex);
      closeSocket(wakeRead);
      closeSocket(wakeWrite);
    }
    running.store(false);
    WSACleanup();
    if (!broken.empty() && !stopping) finish(broken);  // the panel says it, instead of a console that no longer answers
  }

  WSADATA wsaData{};
};

std::string_view HttpRequest::header(std::string_view name) const {
  for (const auto& [key, value] : headers) {
    if (key == name) return value;
  }
  return {};
}

bool HttpRequest::hasHeader(std::string_view name) const {
  return std::any_of(headers.begin(), headers.end(), [&](const auto& h) { return h.first == name; });
}

HttpServer::HttpServer() = default;
HttpServer::~HttpServer() {
  if (impl_) impl_->stop();
}

void HttpServer::start(int port, bool loopbackOnly, HttpHandler handler, HttpReady ready, HttpBodyLimit bodyLimit) {
  if (impl_) impl_->stop();
  impl_ = std::make_shared<Impl>();
  impl_->requestedPort = port;
  impl_->loopbackOnly = loopbackOnly;
  impl_->handler = std::move(handler);
  impl_->ready = std::move(ready);
  impl_->bodyLimit = std::move(bodyLimit);
  impl_->thread = std::thread([self = impl_] { self->run(); });
}

void HttpServer::stop() {
  if (impl_) impl_->stop();
}

bool HttpServer::running() const { return impl_ && impl_->running.load(); }
bool HttpServer::down() const { return impl_ && impl_->failed.load(); }
uint16_t HttpServer::port() const { return impl_ ? impl_->boundPort.load() : 0; }
std::string HttpServer::problem() const {
  if (!impl_) return {};
  std::lock_guard lock(impl_->stateMutex);
  return impl_->error;
}

std::vector<NetworkAdapter> networkAdapters() {
  std::vector<uint8_t> storage(15 * 1024);
  std::vector<NetworkAdapter> out;
  for (int attempt = 0; attempt < 3; attempt++) {
    ULONG bytes = static_cast<ULONG>(storage.size());
    IP_ADAPTER_ADDRESSES* addresses = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(storage.data());
    const DWORD result = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, addresses, &bytes);
    if (result == ERROR_BUFFER_OVERFLOW) {
      storage.resize(bytes);
      continue;
    }
    if (result != NO_ERROR) return out;
    for (const IP_ADAPTER_ADDRESSES* a = addresses; a; a = a->Next) {
      if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
      for (const IP_ADAPTER_UNICAST_ADDRESS* u = a->FirstUnicastAddress; u; u = u->Next) {
        if (!u->Address.lpSockaddr || u->Address.lpSockaddr->sa_family != AF_INET) continue;
        const auto* const ipv4 = reinterpret_cast<const sockaddr_in*>(u->Address.lpSockaddr);
        if ((ntohl(ipv4->sin_addr.s_addr) >> 24) == 127) continue;
        char text[INET_ADDRSTRLEN] = {};
        if (!inet_ntop(AF_INET, &ipv4->sin_addr, text, static_cast<DWORD>(sizeof text))) continue;
        out.push_back({win::utf8(a->FriendlyName), text});
      }
    }
    return out;
  }
  return out;
}

std::string defaultRouteAddress() {
  WSADATA data{};
  if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return {};
  SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  std::string out;
  if (s != INVALID_SOCKET) {
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(9);
    inet_pton(AF_INET, "192.0.2.1", &address.sin_addr);
    if (connect(s, reinterpret_cast<const sockaddr*>(&address), static_cast<int>(sizeof address)) == 0) {
      int length = static_cast<int>(sizeof address);
      if (getsockname(s, reinterpret_cast<sockaddr*>(&address), &length) == 0) {
        char text[INET_ADDRSTRLEN] = {};
        if (inet_ntop(AF_INET, &address.sin_addr, text, static_cast<DWORD>(sizeof text))) out = text;
      }
    }
    closesocket(s);
  }
  WSACleanup();
  return out;
}

std::string computerName() {
  wchar_t name[MAX_COMPUTERNAME_LENGTH + 1] = {};
  DWORD count = static_cast<DWORD>(std::size(name));
  return GetComputerNameW(name, &count) ? win::utf8(std::wstring_view(name, count)) : std::string();
}

}  // namespace omapp::sys
