#include "phone/requests.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <random>
#include <unordered_map>
#include <utility>

namespace omapp {
namespace {

constexpr size_t kMessageMax = 25;
constexpr size_t kVoteMax = 500;
constexpr double kRevoteMs = 10 * 60000;
constexpr size_t kBucketMax = 5000;
constexpr size_t kSearchCacheMax = 200;
constexpr double kSearchCacheMs = 60000;

bool space(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

std::string trimmed(std::string_view text) {
  size_t first = 0, last = text.size();
  while (first < last && space(text[first])) first++;
  while (last > first && space(text[last - 1])) last--;
  return std::string(text.substr(first, last - first));
}

std::string lowerAscii(std::string_view text) {
  std::string out(text);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

size_t characterLength(unsigned char c) {
  if (c < 0x80) return 1;
  if ((c & 0xe0) == 0xc0) return 2;
  if ((c & 0xf0) == 0xe0) return 3;
  if ((c & 0xf8) == 0xf0) return 4;
  return 1;  // damaged input is bounded too, one byte at a time
}

std::string randomParty() {
  static constexpr char kHex[] = "0123456789abcdef";
  std::random_device random;
  std::string out(12, '0');
  for (char& c : out) c = kHex[random() & 15];
  return out;
}

bool truthy(const om::json::Value& v) {
  if (v.isNull()) return false;
  if (v.isBool()) return v.asBool();
  if (v.isNumber()) {
    const double n = v.asNumber(0);
    return n != 0 && !std::isnan(n);
  }
  if (v.isString()) return !v.asString().empty();
  return true;
}

std::string jsString(const om::json::Value& v) {
  if (v.isString()) return v.asString();
  if (v.isNull()) return "null";
  if (v.isBool()) return v.asBool() ? "true" : "false";
  if (v.isNumber()) {
    const double n = v.asNumber(0);
    if (std::isnan(n)) return "NaN";
    if (std::isinf(n)) return n < 0 ? "-Infinity" : "Infinity";
    std::string out;
    om::json::appendNumber(out, n);
    return out;
  }
  if (v.isArray()) {
    std::string out;
    for (size_t i = 0; i < v.size(); i++) {
      if (i) out += ',';
      if (!v.at(i).isNull()) out += jsString(v.at(i));
    }
    return out;
  }
  return "[object Object]";
}

double number(std::string_view text) {
  const std::string s = trimmed(text);
  if (s.empty()) return std::numeric_limits<double>::quiet_NaN();
  char* end = nullptr;
  const double out = std::strtod(s.c_str(), &end);
  return end == s.c_str() + s.size() ? out : std::numeric_limits<double>::quiet_NaN();
}

double guestBpm(const om::json::Value& raw) {
  if (!raw.isNumber() && !raw.isString()) return 0;
  if (raw.isString() && trimmed(raw.asString()).empty()) return 0;
  const double b = raw.isNumber() ? raw.asNumber(0) : number(raw.asString());
  return std::isfinite(b) && b > 0 && b < 1000 ? std::round(b * 10) / 10 : 0;
}

bool pathCharacters(std::string_view text, bool emptyAllowed) {
  if (!emptyAllowed && text.empty()) return false;
  for (const unsigned char c : text) {
    if (c <= 31 || c == 127 || space(static_cast<char>(c)) || c == '"' || c == '\'' || c == '<' || c == '>' || c == '\\') return false;
  }
  return true;
}

std::string cleanLink(std::string_view raw) {
  std::string out = trimmed(raw);
  return out.size() <= 400 ? out : std::string();
}

class Limiter {
 public:
  Limiter(double burst, double refillMs) : burst_(burst), refillMs_(refillMs) {}

  bool take(const std::string& key, double now) {
    auto it = buckets_.find(key);
    if (it == buckets_.end()) {
      if (buckets_.size() >= kBucketMax && !order_.empty()) {
        buckets_.erase(order_.front());
        order_.erase(order_.begin());
      }
      Bucket b{burst_, now};
      it = buckets_.emplace(key, b).first;
      order_.push_back(key);
    } else {
      it->second.tokens = std::min(burst_, it->second.tokens + (now - it->second.at) / refillMs_);
      it->second.at = now;
    }
    if (it->second.tokens < 1) return false;
    it->second.tokens -= 1;
    return true;
  }

  void sweep(double now) {
    for (auto it = buckets_.begin(); it != buckets_.end();) {
      if (now - it->second.at > burst_ * refillMs_) {
        it = buckets_.erase(it);
      } else {
        ++it;
      }
    }
    // The insertion order is only needed by the bounded-memory eviction.
    order_.erase(std::remove_if(order_.begin(), order_.end(), [&](const std::string& key) { return buckets_.find(key) == buckets_.end(); }), order_.end());
  }

 private:
  struct Bucket {
    double tokens = 0;
    double at = 0;
  };
  double burst_, refillMs_;
  std::unordered_map<std::string, Bucket> buckets_;
  std::vector<std::string> order_;
};

}  // namespace

struct Requests::Impl {
  struct Seen {
    std::string key;
    double at = 0;
  };
  struct Cached {
    std::string key;
    double at = 0;
    om::json::Value body;
  };

  std::string party;
  std::vector<GuestVote> votes;  // insertion order is also age order
  std::vector<GuestMessage> msgs;
  std::vector<Seen> seen;
  std::vector<Cached> cache;
  Limiter votesPerAddress{10, 1000};
  Limiter searchesPerAddress{6, 2000};
  Limiter searchesGlobal{20, 1500};

  bool newVote(const std::string& address, const std::string& name, double now) {
    const std::string key = address + '\n' + name;
    auto old = std::find_if(seen.begin(), seen.end(), [&](const Seen& s) { return s.key == key; });
    if (old != seen.end()) {
      if (now - old->at < kRevoteMs) return false;
      seen.erase(old);
    }
    seen.push_back({key, now});
    size_t first = 0;
    while (first < seen.size() && (now - seen[first].at >= kRevoteMs || seen.size() - first > kBucketMax)) first++;
    seen.erase(seen.begin(), seen.begin() + static_cast<std::ptrdiff_t>(first));
    return true;
  }

  void evictOne() {
    if (votes.empty()) return;
    size_t victim = 0;
    for (size_t i = 0; i < votes.size(); i++) {
      if (votes[i].votes < votes[victim].votes) victim = i;
      if (votes[i].votes <= 1) {
        victim = i;
        break;
      }
    }
    votes.erase(votes.begin() + static_cast<std::ptrdiff_t>(victim));
  }

  void sweepCache(double now) {
    size_t first = 0;
    while (first < cache.size() && now - cache[first].at >= kSearchCacheMs) first++;
    cache.erase(cache.begin(), cache.begin() + static_cast<std::ptrdiff_t>(first));
  }
};

Requests::Requests(std::string party) : impl_(std::make_unique<Impl>()) {
  impl_->party = party.empty() ? randomParty() : std::move(party);
}

Requests::~Requests() = default;

std::string Requests::utf8Prefix(std::string_view text, size_t longest) {
  size_t at = 0;
  while (at < text.size()) {
    const size_t n = characterLength(static_cast<unsigned char>(text[at]));
    if (n > longest || at + n > text.size()) break;
    at += n;
    longest -= n;
  }
  return std::string(text.substr(0, at));
}

bool Requests::trackLink(std::string_view raw) {
  const std::string s = cleanLink(raw);
  if (s.empty()) return false;
  const std::string lower = lowerAscii(s);
  constexpr std::string_view prefix = "https://";
  if (lower.rfind(prefix, 0) != 0) return false;
  const size_t slash = lower.find('/', prefix.size());
  if (slash == std::string::npos) return false;
  const std::string_view host(lower.data() + prefix.size(), slash - prefix.size());
  if (host != "soundcloud.com" && host != "www.soundcloud.com" && host != "m.soundcloud.com" && host != "on.soundcloud.com") return false;
  return pathCharacters(std::string_view(s).substr(slash + 1), true);
}

bool Requests::artworkLink(std::string_view raw) {
  const std::string s = cleanLink(raw);
  if (s.empty()) return false;
  const std::string lower = lowerAscii(s);
  constexpr std::string_view prefix = "https://";
  if (lower.rfind(prefix, 0) != 0) return false;
  const size_t slash = lower.find('/', prefix.size());
  if (slash == std::string::npos) return false;
  const std::string_view host(lower.data() + prefix.size(), slash - prefix.size());
  constexpr std::string_view domain = "sndcdn.com";
  if (host.size() < domain.size() || host.substr(host.size() - domain.size()) != domain) return false;
  if (host.size() > domain.size() && host[host.size() - domain.size() - 1] != '.') return false;
  if (host.size() == domain.size() + 1) return false;
  if (host.size() > domain.size() + 1) {
    const std::string_view labels = host.substr(0, host.size() - domain.size() - 1);
    size_t first = 0;
    for (size_t i = 0; i <= labels.size(); i++) {
      if (i != labels.size() && labels[i] != '.') continue;
      if (i == first) return false;
      for (size_t k = first; k < i; k++) {
        const char c = labels[k];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
      }
      first = i + 1;
    }
  }
  return pathCharacters(std::string_view(s).substr(slash + 1), false);
}

bool Requests::record(const om::json::Value& body, const std::string& address, bool local, double nowMs) {
  if (!body.isObject()) return false;
  const om::json::Value& rawMessage = body["msg"];
  if (truthy(rawMessage)) {
    std::string message = trimmed(jsString(rawMessage));
    if (!message.empty()) {
      impl_->msgs.push_back({utf8Prefix(message, 140), nowMs});
      if (impl_->msgs.size() > kMessageMax) impl_->msgs.erase(impl_->msgs.begin(), impl_->msgs.begin() + static_cast<std::ptrdiff_t>(impl_->msgs.size() - kMessageMax));
      return true;
    }
  }

  if (!truthy(body["name"])) return false;
  const std::string key = utf8Prefix(trimmed(jsString(body["name"])), 200);
  if (key.empty()) return false;
  // Bots relaying several people on this PC are deliberately not deduplicated.
  if (!local && !impl_->newVote(address, key, nowMs)) return false;
  auto it = std::find_if(impl_->votes.begin(), impl_->votes.end(), [&](const GuestVote& v) { return v.name == key; });
  if (it == impl_->votes.end()) {
    if (impl_->votes.size() >= kVoteMax) impl_->evictOne();
    impl_->votes.push_back({key, guestBpm(body["bpm"]), 0, {}, {}});
    it = impl_->votes.end() - 1;
  }
  it->votes++;
  const std::string url = body["url"].isString() ? cleanLink(body["url"].asString()) : std::string();
  if (!url.empty() && trackLink(url) && it->url.empty()) it->url = url;
  // Art belongs only to the first link kept, never to a later replacement.
  if (!url.empty() && url == it->url && it->art.empty() && body["art"].isString() && artworkLink(body["art"].asString())) it->art = body["art"].asString();
  return true;
}

GuestSnapshot Requests::snapshot() const {
  GuestSnapshot out;
  out.votes = impl_->votes;
  std::stable_sort(out.votes.begin(), out.votes.end(), [](const GuestVote& a, const GuestVote& b) { return a.votes > b.votes; });
  if (out.votes.size() > 60) out.votes.resize(60);
  out.msgs = impl_->msgs;
  return out;
}

int Requests::count() const {
  int out = static_cast<int>(impl_->msgs.size());
  for (const GuestVote& v : impl_->votes) out += v.votes;
  return out;
}

void Requests::clear() {
  impl_->votes.clear();
  impl_->msgs.clear();
  impl_->seen.clear();
  impl_->cache.clear();
  impl_->party = randomParty();
}

const std::string& Requests::party() const { return impl_->party; }

bool Requests::takeVote(const std::string& address, double nowMs) { return impl_->votesPerAddress.take(address, nowMs); }
bool Requests::takeSearch(const std::string& address, double nowMs) { return impl_->searchesPerAddress.take(address, nowMs); }
bool Requests::takeGlobalSearch(double nowMs) { return impl_->searchesGlobal.take("*", nowMs); }

std::string Requests::searchQuery(std::string_view raw) { return utf8Prefix(trimmed(raw), 100); }
std::string Requests::searchKey(const std::string& query) { return lowerAscii(query); }

bool Requests::cachedSearch(const std::string& key, double nowMs, om::json::Value& out) {
  impl_->sweepCache(nowMs);
  const auto it = std::find_if(impl_->cache.begin(), impl_->cache.end(), [&](const Impl::Cached& c) { return c.key == key; });
  if (it == impl_->cache.end()) return false;
  out = it->body;
  return true;
}

void Requests::cacheSearch(const std::string& key, const om::json::Value& body, double nowMs) {
  const auto it = std::find_if(impl_->cache.begin(), impl_->cache.end(), [&](const Impl::Cached& c) { return c.key == key; });
  if (it != impl_->cache.end()) {
    it->at = nowMs;
    it->body = body;
  } else {
    impl_->cache.push_back({key, nowMs, body});
  }
  if (impl_->cache.size() > kSearchCacheMax) impl_->cache.erase(impl_->cache.begin());
}

void Requests::sweep(double nowMs) {
  impl_->votesPerAddress.sweep(nowMs);
  impl_->searchesPerAddress.sweep(nowMs);
  impl_->searchesGlobal.sweep(nowMs);
  size_t first = 0;
  while (first < impl_->seen.size() && nowMs - impl_->seen[first].at >= kRevoteMs) first++;
  impl_->seen.erase(impl_->seen.begin(), impl_->seen.begin() + static_cast<std::ptrdiff_t>(first));
  impl_->sweepCache(nowMs);
}

}  // namespace omapp
