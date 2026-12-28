#include "phone/phone.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>

#include "gfx/picture.h"
#include "phone/pages.h"
#include "phone/remote.h"
#include "sys/sys.h"
#include "sys/tasks.h"
#include "sys/trace.h"
#include "ui/theme.h"
#include "view/app.h"

namespace omapp {
namespace {

constexpr double kStateShareSeconds = 0.040;
constexpr double kStateFallbackSeconds = 0.250;

double steadySeconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

double clockMs() { return sys::unixTime() * 1000; }

std::string lower(std::string_view text) {
  std::string out(text);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

std::string trim(std::string_view text) {
  size_t first = 0, last = text.size();
  const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; };
  while (first < last && space(text[first])) first++;
  while (last > first && space(text[last - 1])) last--;
  return std::string(text.substr(first, last - first));
}

bool digits(std::string_view text, bool empty = false) {
  if (text.empty()) return empty;
  return std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}

bool ipv4(std::string_view text) {
  size_t first = 0;
  for (int part = 0; part < 4; part++) {
    const size_t dot = text.find('.', first);
    if ((part < 3) == (dot == std::string_view::npos)) return false;
    const size_t end = part == 3 ? text.size() : dot;
    const std::string_view piece = text.substr(first, end - first);
    if (piece.empty() || piece.size() > 3 || !digits(piece)) return false;
    int value = 0;
    for (const char c : piece) value = value * 10 + c - '0';
    if (value > 255) return false;
    first = end + 1;
  }
  return true;
}

bool hexGroup(std::string_view text) {
  if (text.empty() || text.size() > 4) return false;
  return std::all_of(text.begin(), text.end(), [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
  });
}

int ipv6Side(std::string_view text, bool mayHaveAddress) {
  if (text.empty()) return 0;
  int groups = 0;
  size_t first = 0;
  for (;;) {
    const size_t colon = text.find(':', first);
    const size_t end = colon == std::string_view::npos ? text.size() : colon;
    const std::string_view piece = text.substr(first, end - first);
    if (piece.empty()) return -1;
    if (piece.find('.') != std::string_view::npos) {
      if (!mayHaveAddress || end != text.size() || !ipv4(piece)) return -1;
      groups += 2;
    } else {
      if (!hexGroup(piece)) return -1;
      groups++;
    }
    if (colon == std::string_view::npos) break;
    first = colon + 1;
  }
  return groups;
}

bool ipv6(std::string_view text) {
  if (text.empty()) return false;
  const size_t compressed = text.find("::");
  if (compressed != std::string_view::npos && text.find("::", compressed + 2) != std::string_view::npos) return false;
  if (compressed == std::string_view::npos) return ipv6Side(text, true) == 8;
  const int left = ipv6Side(text.substr(0, compressed), false), right = ipv6Side(text.substr(compressed + 2), true);
  return left >= 0 && right >= 0 && left + right < 8;
}

std::string urlDecode(std::string_view text) {
  const auto hex = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  std::string out;
  for (size_t i = 0; i < text.size(); i++) {
    if (text[i] == '+') out += ' ';
    else if (text[i] == '%' && i + 2 < text.size() && hex(text[i + 1]) >= 0 && hex(text[i + 2]) >= 0) {
      out += static_cast<char>((hex(text[i + 1]) << 4) | hex(text[i + 2]));
      i += 2;
    } else {
      out += text[i];  // URLSearchParams leaves a malformed escape alone
    }
  }
  return out;
}

std::string parameter(std::string_view query, std::string_view wanted) {
  size_t first = 0;
  while (first <= query.size()) {
    const size_t amp = query.find('&', first);
    const size_t end = amp == std::string_view::npos ? query.size() : amp;
    const std::string_view item = query.substr(first, end - first);
    const size_t equal = item.find('=');
    if (urlDecode(item.substr(0, equal)) == wanted) return urlDecode(equal == std::string_view::npos ? std::string_view() : item.substr(equal + 1));
    if (amp == std::string_view::npos) break;
    first = amp + 1;
  }
  return {};
}

sys::HttpResponse json(int status, std::string body, std::vector<std::pair<std::string, std::string>> extra = {}) {
  sys::HttpResponse out;
  out.status = status;
  out.body = std::move(body);
  out.contentType = "application/json";
  out.headers = {{"Cache-Control", "no-store"}, {"X-Content-Type-Options", "nosniff"}};
  out.headers.insert(out.headers.end(), extra.begin(), extra.end());
  return out;
}

sys::HttpResponse deny(int status) {
  sys::HttpResponse out;
  out.status = status;
  out.contentType = "text/plain; charset=utf-8";
  out.close = true;
  return out;
}

sys::HttpResponse html(std::string_view page) {
  sys::HttpResponse out;
  out.body = std::string(page);
  out.contentType = "text/html; charset=utf-8";
  out.headers = {{"X-Content-Type-Options", "nosniff"}, {"X-Frame-Options", "DENY"}, {"Referrer-Policy", "no-referrer"}};
  return out;
}

sys::HttpResponse empty(int status = 204) {
  sys::HttpResponse out;
  out.status = status;
  return out;
}

std::string errorBody(const char* code, const char* message) {
  Json body = Json::object();
  body.set("ok", Json::boolean(false));
  body.set("code", Json::string(code));
  body.set("error", Json::string(message));
  body.set("tracks", Json::array());
  return om::json::stringify(body);
}

bool virtualName(const std::string& lowerName) {
  static constexpr std::string_view kParts[] = {"vethernet", "wsl", "hyper-v", "default switch", "virtualbox", "vmware", "vmnet",
                                                "tailscale", "zerotier", "hamachi", "radmin", "nordlynx", "wireguard", "openvpn",
                                                "tap-windows", "wintun", "docker", "npcap", "bluetooth"};
  for (const std::string_view part : kParts) {
    if (lowerName.find(part) != std::string::npos) return true;
  }
  static constexpr std::string_view kPrefixes[] = {"utun", "tun", "tap", "wg", "zt", "docker", "br-", "veth", "virbr", "vboxnet", "vmnet", "bridge"};
  return std::any_of(std::begin(kPrefixes), std::end(kPrefixes), [&](std::string_view prefix) { return lowerName.rfind(prefix, 0) == 0; });
}

int networkScore(const sys::NetworkAdapter& network, const std::string& route) {
  int a = 0, b = 0;
  size_t first = 0;
  for (int part = 0; part < 2; part++) {
    const size_t dot = network.address.find('.', first);
    if (dot == std::string::npos) return 0;
    const std::string piece = network.address.substr(first, dot - first);
    if (!digits(piece)) return 0;
    const int value = std::atoi(piece.c_str());
    if (part == 0) a = value;
    else b = value;
    first = dot + 1;
  }
  const std::string name = lower(network.name);
  const bool privateNet = a == 10 || (a == 172 && b >= 16 && b <= 31) || (a == 192 && b == 168);
  const bool virtualNic = virtualName(name);
  int score = privateNet ? 20 : 0;
  if (a == 100 && b >= 64 && b <= 127) score -= 40;
  if (a == 169 && b == 254) score -= 100;
  if (virtualNic) score -= 50;
  if (network.address == route && privateNet && !virtualNic) score += 40;
  return score;
}

}  // namespace

bool phoneHostOk(std::string_view hostHeader, bool local, std::string_view computer) {
  if (hostHeader.empty()) return local;
  const std::string host = lower(trim(hostHeader));
  std::string name;
  if (!host.empty() && host.front() == '[') {
    const size_t end = host.find(']');
    if (end == std::string::npos) return false;
    const std::string_view tail(host.data() + end + 1, host.size() - end - 1);
    if (!tail.empty() && (tail.front() != ':' || !digits(tail.substr(1)))) return false;
    name = host.substr(1, end - 1);
  } else {
    const size_t colon = host.rfind(':');
    if (colon != std::string::npos) {
      if (host.find(':') != colon || !digits(std::string_view(host).substr(colon + 1))) return false;
      name = host.substr(0, colon);
    } else {
      name = host;
    }
  }
  if (name.empty()) return false;
  if (name.back() == '.') name.pop_back();
  if (ipv4(name) || ipv6(name)) return true;
  const std::string me = lower(trim(computer));
  return name == "localhost" || (!me.empty() && (name == me || name == me + ".local"));
}

bool phoneOriginOk(std::string_view host, std::string_view origin, bool originPresent) {
  return !originPresent || lower(origin) == "http://" + lower(host);
}

struct Phone::Impl : std::enable_shared_from_this<Phone::Impl> {
  struct StateWaiter {
    sys::HttpReply reply;
    double at = 0;
  };

  App& app;
  Phone* owner = nullptr;
  std::atomic<bool> active{true};
  Remote remote;
  Requests requests;
  sys::HttpServer server;
  int requestedPort = 8722, actualPort = 0;
  bool loopbackOnly = false, failed = false;
  std::string problem;
  std::string machine;
  std::vector<sys::NetworkAdapter> candidates;
  uint64_t networkGeneration = 0;

  std::mutex cacheMutex;
  std::string stateJson = "{\"decks\":[],\"xf\":0.5}";
  double stateAt = -1000;
  bool statePosted = false;
  std::vector<StateWaiter> stateWaiters;
  std::array<std::string, 4> waveJson{{"{\"stamp\":0}", "{\"stamp\":0}", "{\"stamp\":0}", "{\"stamp\":0}"}};
  std::string localRequests, remoteRequests;

  struct SearchWaiter {
    sys::HttpReply reply;
  };
  std::unordered_map<std::string, std::vector<SearchWaiter>> pendingSearches;
  int searchesInFlight = 0;
  int lastCount = 0;
  double nextSweep = 0;
  std::unordered_map<std::string, std::string> failures;
  uint64_t shotId = 0;

  explicit Impl(App& a) : app(a), remote(a) { refreshRequests(); }

  void refreshRequests() {
    const GuestSnapshot snapshot = requests.snapshot();
    Json votes = Json::array();
    for (const GuestVote& vote : snapshot.votes) {
      Json item = Json::object();
      item.set("name", Json::string(vote.name));
      item.set("bpm", vote.bpm > 0 ? Json::number(vote.bpm) : Json::null());
      item.set("votes", Json::number(vote.votes));
      if (!vote.url.empty()) item.set("url", Json::string(vote.url));
      if (!vote.art.empty()) item.set("art", Json::string(vote.art));
      votes.push(std::move(item));
    }
    Json messages = Json::array(), noMessages = Json::array();
    for (const GuestMessage& message : snapshot.msgs) {
      Json item = Json::object();
      item.set("msg", Json::string(message.msg));
      item.set("at", Json::number(message.at));
      messages.push(std::move(item));
    }
    Json local = Json::object();
    local.set("votes", votes);
    local.set("msgs", messages);
    local.set("party", Json::string(requests.party()));
    Json distant = Json::object();
    distant.set("votes", std::move(votes));
    distant.set("msgs", std::move(noMessages));
    distant.set("party", Json::string(requests.party()));
    std::lock_guard lock(cacheMutex);
    localRequests = om::json::stringify(local);
    remoteRequests = om::json::stringify(distant);
  }

  void publishState() {
    std::string text = remote.state();
    std::vector<StateWaiter> waiting;
    {
      std::lock_guard lock(cacheMutex);
      stateJson = std::move(text);
      stateAt = steadySeconds();
      statePosted = false;
      for (int d = 0; d < kDecks; d++) waveJson[static_cast<size_t>(d)] = remote.wave(d);
      waiting.swap(stateWaiters);
    }
    for (StateWaiter& waiter : waiting) waiter.reply(json(200, stateJson));
  }

  void askState(sys::HttpReply reply) {
    const double now = steadySeconds();
    bool post = false, immediate = false;
    std::string cached;
    {
      std::lock_guard lock(cacheMutex);
      if (now - stateAt <= kStateShareSeconds) {
        cached = stateJson;
        immediate = true;
      } else {
        stateWaiters.push_back({std::move(reply), now});
        if (!statePosted) {
          statePosted = true;
          post = true;
        }
      }
    }
    if (immediate) {
      reply(json(200, cached));
      return;
    }
    if (post) {
      std::weak_ptr<Impl> weak = shared_from_this();
      app.main.post([weak] {
        const std::shared_ptr<Impl> self = weak.lock();
        if (self && self->active) self->publishState();
      });
    }
  }

  void expireState() {
    const double now = steadySeconds();
    std::vector<StateWaiter> expired;
    std::string cached;
    {
      std::lock_guard lock(cacheMutex);
      cached = stateJson;
      auto it = stateWaiters.begin();
      while (it != stateWaiters.end()) {
        if (now - it->at >= kStateFallbackSeconds) {
          expired.push_back(std::move(*it));
          it = stateWaiters.erase(it);
        } else {
          ++it;
        }
      }
    }
    for (StateWaiter& waiter : expired) waiter.reply(json(200, cached));
  }

  void askLibrary(const std::string& address, bool guest, sys::HttpReply reply) {
    std::weak_ptr<Impl> weak = shared_from_this();
    app.main.post([weak, address, guest, reply = std::move(reply)]() mutable {
      const std::shared_ptr<Impl> self = weak.lock();
      if (self && self->active) reply(json(200, guest ? self->remote.guestLibrary() : self->remote.library(address)));
    });
  }

  void vote(const sys::HttpRequest& request, sys::HttpReply reply) {
    Json body;
    std::string error;
    const bool parsed = om::json::parse(request.body, body, &error);
    std::weak_ptr<Impl> weak = shared_from_this();
    const std::string address = request.address;
    const bool local = request.loopback;
    app.main.post([weak, body = std::move(body), parsed, address, local, reply = std::move(reply)]() mutable {
      const std::shared_ptr<Impl> self = weak.lock();
      if (!self || !self->active) return;
      if (!local && !self->requests.takeVote(address, clockMs())) {
        reply(json(429, "{\"ok\":false,\"code\":\"rate\"}", {{"Retry-After", "2"}}));
        return;
      }
      if (parsed && self->requests.record(body, address, local, clockMs())) self->refreshRequests();
      reply(empty());
    });
  }

  void search(const sys::HttpRequest& request, sys::HttpReply reply) {
    const std::string query = Requests::searchQuery(parameter(request.query, "q"));
    const std::string key = Requests::searchKey(query), address = request.address;
    std::weak_ptr<Impl> weak = shared_from_this();
    app.main.post([weak, query, key, address, reply = std::move(reply)]() mutable {
      const std::shared_ptr<Impl> self = weak.lock();
      if (!self || !self->active) return;
      size_t characters = 0;
      for (const unsigned char c : query) characters += (c & 0xc0) != 0x80 ? 1 : 0;
      if (characters < 2) {
        reply(json(200, "{\"ok\":true,\"tracks\":[]}"));
        return;
      }
      Json cached;
      if (self->requests.cachedSearch(key, clockMs(), cached)) {
        reply(json(200, om::json::stringify(cached)));
        return;
      }
      const auto pending = self->pendingSearches.find(key);
      if (pending != self->pendingSearches.end()) {
        pending->second.push_back({std::move(reply)});
        return;
      }
      if (!self->requests.takeSearch(address, clockMs()) || !self->requests.takeGlobalSearch(clockMs()) || self->searchesInFlight >= 3) {
        reply(json(429, errorBody("rate", "Too many searches, wait a few seconds")));
        return;
      }
      self->pendingSearches[key] = {};
      self->pendingSearches[key].push_back({std::move(reply)});
      self->searchesInFlight++;
      const auto done = [weak, key](bool ok, std::vector<Phone::Hit> hits) {
        const std::shared_ptr<Impl> self = weak.lock();
        if (!self || !self->active) return;
        Json body = Json::object();
        if (!ok) {
          body.set("ok", Json::boolean(false));
          body.set("code", Json::string("unavailable"));
          body.set("error", Json::string("SoundCloud search unavailable"));
          body.set("tracks", Json::array());
        } else {
          Json tracks = Json::array();
          int kept = 0;
          for (const Phone::Hit& hit : hits) {
            if (hit.drm || kept >= 40) continue;
            Json track = Json::object();
            track.set("name", Json::string(hit.name));
            track.set("url", Json::string(hit.url));
            track.set("artist", Json::string(hit.artist));
            track.set("artistUrl", Json::string(hit.artistUrl));
            track.set("art", hit.artwork.empty() ? Json::null() : Json::string(hit.artwork));
            track.set("dur", Json::number(std::round(hit.seconds * 1000)));
            tracks.push(std::move(track));
            kept++;
          }
          body.set("ok", Json::boolean(true));
          body.set("tracks", std::move(tracks));
          self->requests.cacheSearch(key, body, clockMs());
        }
        self->searchesInFlight--;
        std::vector<SearchWaiter> waiting;
        const auto it = self->pendingSearches.find(key);
        if (it != self->pendingSearches.end()) {
          waiting = std::move(it->second);
          self->pendingSearches.erase(it);
        }
        const std::string text = om::json::stringify(body);
        for (SearchWaiter& waiter : waiting) waiter.reply(json(200, text));
      };
      if (self->owner->search) self->owner->search(query, done);
      else done(false, {});
    });
  }

  void shot(sys::HttpReply reply) {
    std::weak_ptr<Impl> weak = shared_from_this();
    app.main.post([weak, reply = std::move(reply)]() mutable {
      const std::shared_ptr<Impl> self = weak.lock();
      if (!self || !self->active) return;
      if (!self->app.renderer) {
        reply(empty(500));
        return;
      }
      auto pixels = std::make_shared<std::vector<uint8_t>>();
      const int width = self->app.ui.d.widthPx(), height = self->app.ui.d.heightPx();
      if (!self->app.renderer->capture(self->app.ui.d, *pixels)) {
        reply(empty(500));
        return;
      }
      const std::string path = sys::join(self->app.options.tempDir, "phone-shot-" + std::to_string(++self->shotId) + ".png");
      self->app.workers.run([path, pixels, width, height] {
        std::string error, body;
        if (writePng(path, pixels->data(), width, height, &error)) sys::readFile(path, body, 64 * 1024 * 1024);
        sys::removeFile(path);
        return body;
      }, [reply = std::move(reply)](std::string body) mutable {
        if (body.empty()) {
          reply(empty(500));
          return;
        }
        sys::HttpResponse out;
        out.body = std::move(body);
        out.contentType = "image/png";
        reply(std::move(out));
      });
    });
  }

  void route(const sys::HttpRequest& request, sys::HttpReply reply) {
    if (!phoneHostOk(request.header("host"), request.loopback, machine) ||
        !phoneOriginOk(request.header("host"), request.header("origin"), request.hasHeader("origin"))) {
      trace(Trace::Phone, [&] { return request.method + " " + request.path + " refused: it comes from another site"; });
      reply(deny(403));
      return;
    }
    trace(Trace::Phone, [&] { return request.method + " " + request.path + (request.loopback ? " (this PC)" : ""); });
    if (request.method == "POST" && request.path == "/cmd") {
      Json body;
      std::string error;
      if (om::json::parse(request.body, body, &error) && body.isObject()) {
        std::weak_ptr<Impl> weak = shared_from_this();
        const std::string address = request.address;
        app.main.post([weak, body = std::move(body), address] {
          const std::shared_ptr<Impl> self = weak.lock();
          if (self && self->active) self->remote.command(body, address);
        });
      }
      reply(empty());
      return;
    }
    if (request.path == "/state") {
      askState(std::move(reply));
      return;
    }
    if (request.path == "/shot") {
      if (!request.loopback) reply(deny(403));
      else shot(std::move(reply));
      return;
    }
    if (request.path == "/wave") {
      const std::string d = parameter(request.query, "d");
      int deck = -1;
      if (d.size() == 1 && d[0] >= '0' && d[0] <= '9') deck = d[0] - '0';
      std::lock_guard lock(cacheMutex);
      reply(json(200, deck >= 0 && deck < kDecks ? waveJson[static_cast<size_t>(deck)] : "{\"stamp\":0}"));
      return;
    }
    if (request.path == "/lib") {
      askLibrary(request.address, false, std::move(reply));
      return;
    }
    if (request.path == "/guest/lib") {
      askLibrary(request.address, true, std::move(reply));
      return;
    }
    if (request.path == "/scsearch") {
      search(request, std::move(reply));
      return;
    }
    if (request.path == "/guest") {
      reply(html(guestPage()));
      return;
    }
    if (request.path == "/requests") {
      std::lock_guard lock(cacheMutex);
      reply(json(200, request.loopback ? localRequests : remoteRequests));
      return;
    }
    if (request.method == "POST" && request.path == "/vote") {
      vote(request, std::move(reply));
      return;
    }
    reply(html(remotePage()));
  }

  void refreshNetworks() {
    const uint64_t generation = ++networkGeneration;
    std::weak_ptr<Impl> weak = shared_from_this();
    app.workers.run([] {
      struct Scan {
        std::vector<sys::NetworkAdapter> candidates;
        std::string route;
      };
      Scan scan{sys::networkAdapters(), sys::defaultRouteAddress()};
      std::stable_sort(scan.candidates.begin(), scan.candidates.end(), [&](const sys::NetworkAdapter& a, const sys::NetworkAdapter& b) {
        return networkScore(a, scan.route) > networkScore(b, scan.route);
      });
      return scan;
    }, [weak, generation](auto scan) {
      const std::shared_ptr<Impl> self = weak.lock();
      if (self && self->active && generation == self->networkGeneration) self->candidates = std::move(scan.candidates);
    });
  }
};

Phone::Phone(App& app) : impl_(std::make_shared<Impl>(app)) {
  impl_->owner = this;
  impl_->machine = sys::computerName();
}

Phone::~Phone() { stop(); }

void Phone::start(int port, bool loopbackOnly) {
  if (!impl_->active) return;
  if (impl_->server.running()) {
    impl_->refreshNetworks();
    return;
  }
  impl_->requestedPort = port;
  impl_->loopbackOnly = loopbackOnly;
  impl_->failed = false;
  impl_->problem.clear();
  std::weak_ptr<Impl> weak = impl_;
  impl_->server.start(port, loopbackOnly, [weak](const sys::HttpRequest& request, sys::HttpReply reply) {
    const std::shared_ptr<Impl> self = weak.lock();
    if (self && self->active) self->route(request, std::move(reply));
  }, [weak](uint16_t port, const std::string& error) {
    const std::shared_ptr<Impl> self = weak.lock();
    if (!self) return;
    self->app.main.post([weak, port, error] {
      const std::shared_ptr<Impl> self = weak.lock();
      if (!self || !self->active) return;
      self->actualPort = static_cast<int>(port);
      self->failed = !error.empty();
      self->problem = error;
      logLine(error.empty() ? "[phone] listening on port " + std::to_string(port) : "[phone] not listening: " + error);
    });
  }, [](std::string_view method, std::string_view target) -> size_t {
    if (method == "POST") {
      const size_t end = target.find('?');
      const std::string_view path = target.substr(0, end);
      if (path == "/vote") return 16 * 1024;
      if (path == "/cmd") return 64 * 1024;
    }
    return 64 * 1024;
  });
  impl_->refreshNetworks();
}

void Phone::stop() {
  if (!impl_->active.exchange(false)) return;
  impl_->server.stop();
  std::lock_guard lock(impl_->cacheMutex);
  impl_->stateWaiters.clear();
}

void Phone::update() {
  if (!impl_->active) return;
  impl_->expireState();
  const double now = clockMs();
  if (now >= impl_->nextSweep) {
    impl_->nextSweep = now + 60000;
    impl_->requests.sweep(now);
  }
  const int nowCount = impl_->requests.count();
  if (nowCount > impl_->lastCount) {
    const GuestSnapshot snapshot = impl_->requests.snapshot();
    if (!snapshot.votes.empty()) {
      const GuestVote& top = snapshot.votes.front();
      impl_->app.flash(tr("guest_new_request", {{"name", top.name}, {"votes", top.votes}}));
    } else {
      impl_->app.flash(std::string(tr("guest_new_message")));
    }
  }
  impl_->lastCount = nowCount;
}

int Phone::count() const { return impl_->requests.count(); }
bool Phone::down() const { return impl_->failed; }
std::string Phone::problem() const { return impl_->problem; }

void Phone::toggle() {
  open_ = !open_;
  if (open_) impl_->refreshNetworks();
}

Phone::Info Phone::info() const {
  Info out;
  out.ok = !impl_->failed;
  out.error = impl_->problem;
  out.candidates.reserve(impl_->candidates.size());
  for (const sys::NetworkAdapter& network : impl_->candidates) out.candidates.push_back({network.name, network.address});
  const std::string chosen = impl_->app.settings.text("remoteIface");
  const sys::NetworkAdapter* pick = nullptr;
  for (const sys::NetworkAdapter& network : impl_->candidates) {
    if (network.name == chosen) {
      pick = &network;
      out.iface = network.name;
      break;
    }
  }
  if (!pick && !impl_->candidates.empty()) pick = &impl_->candidates.front();
  out.url = "http://" + (pick ? pick->address : "localhost") + ":" + std::to_string(impl_->actualPort ? impl_->actualPort : impl_->requestedPort);
  return out;
}

void Phone::retry() {
  if (impl_->failed) start(impl_->requestedPort, impl_->loopbackOnly);
  else impl_->refreshNetworks();
}

void Phone::selectNetwork(const std::string& name) {
  impl_->app.settings.setText("remoteIface", Requests::utf8Prefix(name, 200));
}

GuestSnapshot Phone::snapshot() const { return impl_->requests.snapshot(); }

void Phone::clear() {
  impl_->requests.clear();
  impl_->failures.clear();
  impl_->refreshRequests();
  scroll_ = {};
}

TrackPtr Phone::ownTrack(const std::string& name) const {
  const std::string key = Requests::utf8Prefix(trim(name), 200);
  const auto match = [&](const TrackPtr& track) { return track && track->playable() && !track->name.empty() && Requests::utf8Prefix(trim(track->name), 200) == key; };
  if (impl_->app.browser) {
    for (const TrackPtr& track : impl_->app.browser->rows()) {
      if (match(track)) return track;
    }
  }
  for (const std::shared_ptr<Playlist>& playlist : impl_->app.library.playlists) {
    if (!playlist) continue;
    for (const TrackPtr& track : playlist->tracks) {
      if (match(track)) return track;
    }
  }
  for (const TrackPtr& track : impl_->app.library.history) {
    if (match(track)) return track;
  }
  return nullptr;
}

void Phone::loadRequest(const GuestVote& vote) {
  impl_->failures.erase(vote.name);
  if (const TrackPtr track = ownTrack(vote.name)) {
    impl_->app.load(impl_->app.active, track);
    closePanel();
    return;
  }
  if (!vote.url.empty() && Requests::trackLink(vote.url) && openLink) {
    impl_->app.flash(tr("guest_loading_sc", {{"name", vote.name}}));
    const std::string name = vote.name, url = vote.url;
    std::weak_ptr<Impl> weak = impl_;
    openLink(url, [this, weak, name](TrackPtr track) {
      const std::shared_ptr<Impl> self = weak.lock();
      if (!self || !self->active) return;
      if (track) {
        self->app.load(self->app.active, track);
        closePanel();
      } else {
        const std::string reason = tr("guest_sc_load_failed", {{"name", name}});
        self->failures[name] = reason;
        self->app.flash(reason, 8);
      }
    });
    return;
  }
  const std::string reason = tr("guest_track_not_found", {{"name", vote.name}});
  impl_->failures[vote.name] = reason;
  impl_->app.flash(reason, 8);
}

std::string Phone::requestError(const std::string& name) const {
  const auto it = impl_->failures.find(name);
  return it == impl_->failures.end() ? std::string() : it->second;
}

}  // namespace omapp
