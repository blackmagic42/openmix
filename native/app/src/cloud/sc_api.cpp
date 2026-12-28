// SoundCloud v2. The playback cache is the only destination of audio.
#include "cloud/sc_api.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace omapp {
namespace {

const std::string api = "https://api-v2.soundcloud.com";
constexpr size_t audioLimit = size_t{2} << 30;

bool cancelled(const sys::CancelFlag& flag) {
  return flag && flag->load();
}

std::string_view trim(std::string_view s) {
  const size_t first = s.find_first_not_of(" \t\r\n");
  if (first == std::string_view::npos) return {};
  return s.substr(first, s.find_last_not_of(" \t\r\n") - first + 1);
}

std::string lower(std::string_view s) {
  std::string out(s);
  for (char& ch : out) if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + ('a' - 'A'));
  return out;
}

bool digits(std::string_view s) {
  return !s.empty() && s.find_first_not_of("0123456789") == std::string_view::npos;
}

bool validClient(std::string_view s) {
  return s.size() >= 20 && s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") == std::string_view::npos;
}

std::string idOf(const Json& value) {
  if (value.isString()) return digits(value.asString()) ? value.asString() : std::string{};
  const double n = value.asNumber(0);
  if (!(n > 0 && n <= 9007199254740991.0 && std::floor(n) == n)) return {};
  return std::to_string(static_cast<uint64_t>(n));
}

std::string hostOf(std::string_view url, bool allowHttp = false) {
  for (const char ch : url) {
    if (static_cast<unsigned char>(ch) <= 32 || ch == '\\' || ch == 127) return {};
  }
  const size_t sep = url.find("://");
  if (sep == std::string_view::npos) return {};
  const std::string scheme = lower(url.substr(0, sep));
  if (scheme != "https" && !(allowHttp && scheme == "http")) return {};
  url.remove_prefix(sep + 3);
  const size_t slash = url.find('/');
  if (slash == std::string_view::npos || slash == 0) return {};
  const std::string host = lower(url.substr(0, slash));
  if (host.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-") != std::string::npos) return {};
  if (host.front() == '.' || host.back() == '.' || host.find("..") != std::string::npos) return {};
  return host;
}

bool apiUrl(std::string_view url) {
  return hostOf(url) == "api-v2.soundcloud.com";
}

std::string queryPart(const std::string& url, const std::string& cid) {
  if (cid.empty() || url.find("client_id=") != std::string::npos) return url;
  return url + (url.find('?') == std::string::npos ? "?" : "&") + "client_id=" + cid;
}

std::string scriptClient(std::string_view source) {
  size_t pos = 0;
  while ((pos = source.find("client_id", pos)) != std::string_view::npos) {
    pos += 9;
    auto rest = trim(source.substr(pos));
    if (rest.empty() || (rest.front() != ':' && rest.front() != '=')) continue;
    rest = trim(rest.substr(1));
    if (rest.empty() || rest.front() != '"') continue;
    rest.remove_prefix(1);
    const size_t end = rest.find('"');
    if (end != std::string_view::npos && validClient(rest.substr(0, end))) return std::string(rest.substr(0, end));
  }
  return {};
}

bool encrypted(const Json& coding) {
  return lower(coding["format"]["protocol"].asString()).find("encrypted") != std::string::npos;
}

int score(const Json& coding) {
  const auto& protocol = coding["format"]["protocol"].asString();
  const auto& mime = coding["format"]["mime_type"].asString();
  const bool mpeg = mime.find("mpeg") != std::string::npos;
  if (protocol == "progressive") return mpeg ? 0 : 1;
  if (protocol == "hls" && mpeg) return 2;
  if (protocol == "hls" && (mime.find("mp4") != std::string::npos || mime.find("aac") != std::string::npos)) return 3;
  return 4;
}

// SoundCloud dates are ISO 8601. Ignore an invalid date instead of dating a like from the upload.
double dateMs(std::string_view s) {
  using namespace std::chrono;
  const auto number = [s](size_t at, size_t count) {
    if (at + count > s.size() || !digits(s.substr(at, count))) return -1;
    int n = 0;
    const auto parsed = std::from_chars(s.data() + at, s.data() + at + count, n);
    return parsed.ec == std::errc{} ? n : -1;
  };
  if (s.size() < 19 || s[4] != '-' || s[7] != '-' || (s[10] != 'T' && s[10] != ' ') || s[13] != ':' || s[16] != ':') return 0;
  const int y = number(0, 4), m = number(5, 2), d = number(8, 2);
  const int h = number(11, 2), minute = number(14, 2), sec = number(17, 2);
  if (y < 0 || m < 1 || d < 1 || h < 0 || h > 23 || minute < 0 || minute > 59 || sec < 0 || sec > 59) return 0;
  const year_month_day date{year{y}, month{static_cast<unsigned>(m)}, day{static_cast<unsigned>(d)}};
  if (!date.ok()) return 0;
  size_t pos = 19;
  int fraction = 0;
  if (pos < s.size() && s[pos] == '.') {
    ++pos;
    int factor = 100;
    while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
      fraction += (s[pos++] - '0') * factor;
      factor /= 10;
    }
  }
  int offset = 0;
  if (pos < s.size() && (s[pos] == '+' || s[pos] == '-')) {
    const int sign = s[pos++] == '+' ? 1 : -1;
    const int oh = number(pos, 2);
    pos += 2;
    if (pos < s.size() && s[pos] == ':') ++pos;
    const int om = number(pos, 2);
    pos += 2;
    if (oh < 0 || oh > 23 || om < 0 || om > 59) return 0;
    offset = sign * (oh * 60 + om);
  } else if (pos < s.size() && s[pos] == 'Z') {
    ++pos;
  }
  if (pos != s.size()) return 0;
  const auto time = sys_days{date} + hours{h} + minutes{minute - offset} + seconds{sec} + milliseconds{fraction};
  return static_cast<double>(duration_cast<milliseconds>(time.time_since_epoch()).count());
}

ScPlaylist playlistOf(const Json& item) {
  ScPlaylist out;
  out.name = item["title"].asString();
  out.permalink = item["permalink_url"].asString();
  const double count = item["track_count"].asNumber(-1);
  if (count >= 0 && count <= static_cast<double>((std::numeric_limits<int>::max)())) out.count = static_cast<int>(count);
  return out;
}

std::string relativeUrl(std::string_view part, const std::string& base) {
  if (part.empty() || !ScApi::isCdn(base)) return {};
  if (part.starts_with("//")) return "https:" + std::string(part);
  if (part.find("://") != std::string_view::npos) return std::string(part);
  const size_t root = base.find('/', 8);
  if (root == std::string::npos) return {};
  const std::string clean = base.substr(0, base.find_first_of("?#"));
  if (part.front() == '?') return clean + std::string(part);
  const std::string path = part.front() == '/' ? std::string(part) : clean.substr(root, clean.rfind('/') - root + 1) + std::string(part);
  const size_t suffix = path.find_first_of("?#");
  const std::string_view body = std::string_view(path).substr(0, suffix);
  std::vector<std::string_view> components;
  size_t start = 1;
  while (start <= body.size()) {
    const size_t end = body.find('/', start);
    const auto piece = body.substr(start, end - start);
    if (piece == "..") {
      if (!components.empty()) components.pop_back();
    } else if (piece != ".") {
      components.push_back(piece);
    }
    if (end == std::string_view::npos) break;
    start = end + 1;
  }
  std::string out = base.substr(0, root);
  for (const auto piece : components) {
    out += '/';
    out += piece;
  }
  if (suffix != std::string::npos) out += path.substr(suffix);
  return out;
}

}  // namespace

struct ScApi::Failure {
  std::string code;
  int status = 0;
  bool expired = false;
};

ScApi::ScApi(Fetch transport, Wait delay) : fetch_(std::move(transport)), wait_(std::move(delay)) {
  if (!wait_) {
    wait_ = [](int ms, const sys::CancelFlag& flag) {
      while (ms > 0 && !cancelled(flag)) {
        const int slice = (std::min)(ms, 50);
        std::this_thread::sleep_for(std::chrono::milliseconds(slice));
        ms -= slice;
      }
    };
  }
}

bool ScApi::isLink(std::string_view url) {
  const auto host = hostOf(trim(url), true);
  return host == "soundcloud.com" || host == "www.soundcloud.com" || host == "m.soundcloud.com" || host == "on.soundcloud.com";
}

bool ScApi::isCdn(std::string_view url) {
  const auto host = hostOf(url);
  // Images and scripts come from the first domain, audio streams now come from the second.
  return host == "sndcdn.com" || host.ends_with(".sndcdn.com") || host.ends_with(".soundcloud.cloud");
}

void ScApi::setClientId(const std::string& value) {
  std::lock_guard lock(clientMutex_);
  clientId_ = validClient(value) ? value : std::string{};
}

std::string ScApi::clientId() const {
  std::lock_guard lock(clientMutex_);
  return clientId_;
}

// ---- Public client and account identity ----

std::string ScApi::ensureClientId(const ScRequest& request, const std::string& rejected) {
  const auto current = clientId();
  if (!current.empty() && current != rejected) return current;
  std::lock_guard discovery(discoveryMutex_);
  const auto updated = clientId();
  if (!updated.empty() && updated != rejected) return updated;
  if (cancelled(request.cancel)) throw Failure{"cancelled"};
  sys::WebRequest page;
  page.url = "https://soundcloud.com";
  page.cancel = request.cancel;
  const auto home = fetch_(page);
  if (!home.ok()) throw Failure{cancelled(request.cancel) ? "cancelled" : "client-id", home.status};
  std::vector<std::string> scripts;
  size_t pos = 0;
  while ((pos = home.body.find("<script", pos)) != std::string::npos) {
    const size_t end = home.body.find('>', pos);
    if (end == std::string::npos) break;
    const auto tag = std::string_view(home.body).substr(pos, end - pos);
    pos = end + 1;
    const size_t src = tag.find("src=\"");
    if (src == std::string_view::npos) continue;
    const size_t close = tag.find('"', src + 5);
    if (close == std::string_view::npos) continue;
    std::string url(tag.substr(src + 5, close - src - 5));
    if (url.starts_with("//")) url = "https:" + url;
    if (isCdn(url) && url.ends_with(".js")) scripts.push_back(std::move(url));
  }
  for (auto it = scripts.rbegin(); it != scripts.rend(); ++it) {
    if (cancelled(request.cancel)) throw Failure{"cancelled"};
    page.url = *it;
    const auto script = fetch_(page);
    if (!script.ok() || (!script.url.empty() && !isCdn(script.url))) continue;
    const auto found = scriptClient(script.body);
    if (!found.empty()) {
      setClientId(found);
      return found;
    }
  }
  throw Failure{cancelled(request.cancel) ? "cancelled" : "client-id"};
}

bool ScApi::tokenReallyDead(const ScRequest& request) {
  if (request.token.empty() || cancelled(request.cancel)) return false;
  std::lock_guard probe(probeMutex_);
  using Clock = std::chrono::steady_clock;
  if (probeToken_ == request.token && Clock::now() - probeAt_ < std::chrono::seconds(30)) return probeDead_;
  if (cancelled(request.cancel)) return false;
  sys::WebRequest check;
  check.url = api + "/me";
  check.headers = {{"Accept", "application/json"}, {"Authorization", "OAuth " + request.token}};
  check.cancel = request.cancel;
  check.redirects = 0;
  const auto answer = fetch_(check);
  if (cancelled(request.cancel)) return false;
  // Without a client_id, only this 401 proves the account needs to reconnect.
  probeDead_ = answer.status == 401 && answer.error.empty();
  probeToken_ = request.token;
  probeAt_ = Clock::now();
  return probeDead_;
}

Json ScApi::getJson(const std::string& url, const ScRequest& request, bool keepToken) {
  if (!apiUrl(url)) throw Failure{"bad-url"};
  sys::WebRequest get;
  get.url = url;
  get.cancel = request.cancel;
  get.redirects = 0;  // Never forward the account header to a different host.
  get.headers.emplace_back("Accept", "application/json");
  if (!request.token.empty()) {
    if (request.token.find_first_of("\r\n") != std::string::npos) throw Failure{"login"};
    get.headers.emplace_back("Authorization", "OAuth " + request.token);
  }
  sys::WebAnswer reply;
  for (int i = 0; i <= 2; ++i) {
    if (i != 0) wait_(1200 * i, request.cancel);
    if (cancelled(request.cancel)) throw Failure{"cancelled"};
    reply = fetch_(get);
    if (reply.status != 429) break;
  }
  if (cancelled(request.cancel)) throw Failure{"cancelled"};
  // A stream authorization failure says nothing about the account.
  if (reply.status == 401 && !keepToken && tokenReallyDead(request)) throw Failure{"expired", 401, true};
  if (!reply.ok()) {
    if (!reply.error.empty()) throw Failure{reply.error, reply.status};
    throw Failure{reply.status == 429 ? "rate" : "http", reply.status};
  }
  Json result;
  std::string error;
  if (!om::json::parse(reply.body, result, &error)) throw Failure{"json"};
  return result;
}

void ScApi::attempt(ScResult& result, const ScRequest& request, bool optionalId,
                    const std::function<void(const std::string&)>& work) {
  std::string cid;
  try {
    try {
      cid = ensureClientId(request);
    } catch (const Failure& failure) {
      if (!optionalId || failure.code == "cancelled") throw;
    }
    try {
      work(cid);
    } catch (const Failure& failure) {
      if (failure.code != "http" || (failure.status != 401 && failure.status != 403)) throw;
      // A CDN refusal cannot be cured by renewing the public client.
      cid = ensureClientId(request, cid);
      work(cid);
    }
    if (cancelled(request.cancel)) throw Failure{"cancelled"};
  } catch (const Failure& failure) {
    result.error = cancelled(request.cancel) ? "cancelled" : failure.code;
    result.status = failure.status;
    result.expired = failure.expired && !cancelled(request.cancel);
  } catch (...) {
    result.error = cancelled(request.cancel) ? "cancelled" : "offline";
  }
}

// ---- Catalogue ----

ScTrack ScApi::simplify(const Json& track) {
  ScTrack out;
  out.id = idOf(track["id"]);
  out.artist = track["user"]["username"].asString();
  out.artistUrl = track["user"]["permalink_url"].asString();
  const auto& title = track["title"].asString();
  out.name = (out.artist.empty() ? "?" : out.artist) + " - " + (title.empty() ? out.id : title);
  out.duration = track["duration"].asNumber(0) / 1000.0;
  out.fullDuration = track["full_duration"].asNumber(0) / 1000.0;
  out.permalink = track["permalink_url"].asString();
  out.policy = track["policy"].asString();
  out.blocked = out.policy == "BLOCK";
  out.streamable = track["streamable"].asBool(true) && !out.blocked;
  out.snipped = track["snipped"].asBool();
  const auto& codings = track["media"]["transcodings"].items();
  out.drm = !codings.empty() && std::all_of(codings.begin(), codings.end(), encrypted);
  for (const auto& coding : codings) if (coding["snipped"].asBool()) out.snipped = true;
  out.artwork = track["artwork_url"].asString();
  const size_t pos = out.artwork.find("-large");
  if (pos != std::string::npos) out.artwork.replace(pos, 6, "-t500x500");
  out.waveform = track["waveform_url"].asString();
  return out;
}

std::vector<ScTrack> ScApi::hydrate(const std::vector<Json>& entries, const std::string& cid, const ScRequest& request) {
  std::vector<std::string> stubs;
  for (const auto& entry : entries) {
    const auto id = idOf(entry["id"]);
    if (entry["title"].asString().empty() && !id.empty()) stubs.push_back(id);
  }
  std::unordered_map<std::string, ScTrack> byId;
  for (size_t i = 0; i < stubs.size(); i += 30) {
    std::string ids;
    const size_t end = (std::min)(i + 30, stubs.size());
    for (size_t j = i; j < end; ++j) {
      if (!ids.empty()) ids += ',';
      ids += stubs[j];
    }
    try {
      const auto full = getJson(api + "/tracks?ids=" + ids + "&client_id=" + cid, request);
      for (const auto& track : full.items()) {
        auto row = simplify(track);
        if (!row.id.empty()) byId.insert_or_assign(row.id, row);
      }
    } catch (const Failure& failure) {
      if (failure.expired || failure.code == "cancelled") throw;
      // One unavailable batch does not hide the rest of the playlist.
    }
  }
  std::vector<ScTrack> rows;
  rows.reserve(entries.size());
  for (const auto& entry : entries) {
    ScTrack row;
    if (!entry["title"].asString().empty()) {
      row = simplify(entry);
    } else {
      const auto it = byId.find(idOf(entry["id"]));
      if (it == byId.end()) continue;
      row = it->second;
    }
    if (row.id.empty()) continue;
    row.addedAt = dateMs(entry["added_at"].asString());
    rows.push_back(std::move(row));
  }
  return rows;
}

ScList ScApi::me(const ScRequest& request) {
  ScList out;
  if (request.token.empty()) {
    out.error = "login";
    return out;
  }
  attempt(out, request, true, [&](const std::string& cid) {
    const auto identity = getJson(queryPart(api + "/me", cid), request);
    out.username = identity["username"].asString();
    out.userId = idOf(identity["id"]);
    if (out.userId.empty()) throw Failure{"login"};
  });
  return out;
}

ScList ScApi::playlists(const ScRequest& request) {
  ScList out;
  out.folders = true;
  if (request.token.empty()) {
    out.error = "login";
    return out;
  }
  attempt(out, request, true, [&](const std::string& cid) {
    const auto identity = getJson(queryPart(api + "/me", cid), request);
    out.username = identity["username"].asString();
    out.userId = idOf(identity["id"]);
    if (out.userId.empty()) throw Failure{"login"};
    out.title = out.username;
    out.playlists.clear();
    out.playlists.push_back(ScPlaylist{"", "", -1, true});
    std::unordered_set<std::string> seen;
    const auto collect = [&](const std::string& path, bool wrapped) {
      try {
        const auto page = getJson(queryPart(api + path + "?limit=100", cid), request);
        for (const auto& item : page["collection"].items()) {
          auto row = playlistOf(wrapped ? item["playlist"] : item);
          if (!row.permalink.empty() && seen.insert(row.permalink).second) out.playlists.push_back(std::move(row));
        }
      } catch (const Failure& failure) {
        if (failure.expired || failure.code == "cancelled") throw;
        // Either endpoint can be unavailable independently.
      }
    };
    collect("/me/library/all", true);
    collect("/users/" + out.userId + "/playlists", false);
  });
  return out;
}

ScList ScApi::likes(const ScRequest& request) {
  ScList out;
  if (request.token.empty()) {
    out.error = "login";
    return out;
  }
  attempt(out, request, true, [&](const std::string& cid) {
    const auto identity = getJson(queryPart(api + "/me", cid), request);
    out.username = identity["username"].asString();
    out.userId = idOf(identity["id"]);
    if (out.userId.empty()) throw Failure{"login"};
    std::vector<Json> raw;
    std::string url = queryPart(api + "/users/" + out.userId + "/track_likes?limit=100&linked_partitioning=1", cid);
    for (int page = 0; page < 10 && !url.empty(); ++page) {
      const auto reply = getJson(url, request);
      for (const auto& item : reply["collection"].items()) {
        const bool wrapped = item["track"].isObject();
        Json track = wrapped ? item["track"] : item;
        if (idOf(track["id"]).empty()) continue;
        if (wrapped) track.set("added_at", item["created_at"].isNull() ? item["added_at"] : item["created_at"]);
        raw.push_back(std::move(track));
      }
      url = reply["next_href"].asString();
      if (!url.empty()) url = queryPart(url, cid);
    }
    out.tracks = hydrate(raw, cid, request);
  });
  return out;
}

ScList ScApi::resolve(const std::string& url, const ScRequest& request) {
  ScList out;
  if (!isLink(url)) {
    out.error = "bad-url";
    return out;
  }
  attempt(out, request, false, [&](const std::string& cid) {
    const auto obj = getJson(api + "/resolve?url=" + sys::urlEncode(trim(url)) + "&client_id=" + cid, request);
    const auto& kind = obj["kind"].asString();
    out.title = obj["title"].asString();
    out.tracks.clear();
    out.playlists.clear();
    out.folders = kind == "user";
    if (kind == "playlist") {
      out.tracks = hydrate(obj["tracks"].items(), cid, request);
    } else if (kind == "user") {
      out.userId = idOf(obj["id"]);
      if (out.userId.empty()) throw Failure{"bad-url"};
      out.title = obj["username"].asString();
      const auto page = getJson(api + "/users/" + out.userId + "/playlists?client_id=" + cid + "&limit=50", request);
      for (const auto& item : page["collection"].items()) out.playlists.push_back(playlistOf(item));
    } else if (kind == "track") {
      auto track = simplify(obj);
      if (track.id.empty()) throw Failure{"not-found"};
      out.tracks.push_back(std::move(track));
    } else {
      throw Failure{"unsupported"};
    }
  });
  return out;
}

ScList ScApi::search(const std::string& query, const ScRequest& request) {
  ScList out;
  const auto q = trim(query);
  if (q.empty()) {
    out.error = "empty";
    return out;
  }
  attempt(out, request, false, [&](const std::string& cid) {
    const auto page = getJson(api + "/search/tracks?q=" + sys::urlEncode(q) + "&client_id=" + cid + "&limit=50", request);
    out.tracks.clear();
    for (const auto& item : page["collection"].items()) {
      const auto& kind = item["kind"].asString();
      if (!kind.empty() && kind != "track") continue;
      auto row = simplify(item);
      // The legacy streamable flag is false even on some playable tracks.
      if (!row.id.empty() && !row.blocked) out.tracks.push_back(std::move(row));
    }
  });
  return out;
}

// ---- Published artwork and waveform ----

sys::WebAnswer ScApi::artwork(const std::string& url, const sys::CancelFlag& cancel) {
  if (!isCdn(url) || cancelled(cancel)) return {};
  sys::WebRequest get;
  get.url = url;
  get.limit = size_t{5} << 20;
  get.timeout = 15;
  get.cancel = cancel;
  auto reply = fetch_(get);
  if (!reply.ok() || cancelled(cancel) || (!reply.url.empty() && !isCdn(reply.url)) || reply.body.size() > get.limit) return {};
  const auto header = reply.header("content-type");
  const auto mime = lower(trim(header.substr(0, header.find(';'))));
  if (!mime.starts_with("image/") || mime.size() <= 6 || mime.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.+-", 6) != std::string::npos) {
    return {};
  }
  return reply;
}

std::vector<double> ScApi::waveform(const std::string& url, const sys::CancelFlag& cancel) {
  if (!isCdn(url) || cancelled(cancel)) return {};
  sys::WebRequest get;
  get.url = url;
  get.cancel = cancel;
  const auto plain = url.substr(0, url.find('?'));
  if (lower(plain).ends_with(".png")) get.url = plain.substr(0, plain.size() - 4) + ".json";
  const auto reply = fetch_(get);
  if (!reply.ok() || cancelled(cancel) || (!reply.url.empty() && !isCdn(reply.url))) return {};
  Json data;
  std::string error;
  if (!om::json::parse(reply.body, data, &error) || !data["samples"].isArray()) return {};
  const auto& src = data["samples"].items();
  const size_t n = (std::min)(size_t{600}, src.size());
  std::vector<double> out(n, 0);
  for (size_t i = 0; i < n; ++i) {
    const size_t first = i * src.size() / n;
    const size_t end = (std::max)(first + 1, (i + 1) * src.size() / n);
    for (size_t k = first; k < end; ++k) out[i] = (std::max)(out[i], src[k].asNumber(0));
  }
  return out;
}

// ---- Playback ----

std::vector<std::string> ScApi::hlsParts(std::string_view playlist, const std::string& base) {
  std::vector<std::string> parts;
  std::string init;
  if (!isCdn(base)) return {};
  while (!playlist.empty()) {
    const size_t end = playlist.find('\n');
    const auto line = trim(playlist.substr(0, end));
    if (end == std::string_view::npos) playlist = {};
    else playlist.remove_prefix(end + 1);
    if (line.empty()) continue;
    if (line.starts_with("#EXT-X-KEY:") && trim(line.substr(11)) != "METHOD=NONE") return {};
    if (line.starts_with("#EXT-X-SESSION-KEY:") || line.starts_with("#EXT-X-STREAM-INF:") || line.starts_with("#EXT-X-BYTERANGE:")) return {};
    if (line.starts_with("#EXT-X-MAP:")) {
      const size_t at = line.find("URI=\"");
      if (at == std::string_view::npos || line.find("BYTERANGE=") != std::string_view::npos) return {};
      const size_t close = line.find('"', at + 5);
      if (close == std::string_view::npos) return {};
      const auto path = relativeUrl(line.substr(at + 5, close - at - 5), base);
      if (!isCdn(path) || (!init.empty() && init != path)) return {};
      init = path;
    } else if (!line.starts_with('#')) {
      auto path = relativeUrl(line, base);
      if (!isCdn(path)) return {};
      parts.push_back(std::move(path));
    }
  }
  if (parts.empty()) return {};
  // fMP4 media starts with styp. The decoder needs the initialization box first.
  if (!init.empty()) parts.insert(parts.begin(), std::move(init));
  return parts;
}

std::string ScApi::binary(const std::string& url, const sys::CancelFlag& cancel, size_t limit, const Progress& progress) {
  if (!isCdn(url)) throw Failure{"stream-host"};
  if (limit == 0) throw Failure{"too-big"};
  sys::WebRequest get;
  get.url = url;
  get.cancel = cancel;
  get.limit = limit;
  if (progress) {
    get.progress = [progress](uint64_t received, uint64_t total) {
      if (total != 0) progress((std::min)(1.0, static_cast<double>(received) / static_cast<double>(total)));
    };
  }
  sys::WebAnswer reply;
  for (int i = 0; i <= 2; ++i) {
    if (i != 0) wait_(900 * i, cancel);
    if (cancelled(cancel)) throw Failure{"cancelled"};
    reply = fetch_(get);
    if (reply.status != 429 && reply.status < 500) break;
  }
  if (cancelled(cancel)) throw Failure{"cancelled"};
  if (!reply.ok()) throw Failure{reply.error.empty() ? "cdn" : reply.error, reply.status};
  if (!reply.url.empty() && !isCdn(reply.url)) throw Failure{"stream-host"};
  if (reply.body.size() > limit) throw Failure{"too-big"};
  return std::move(reply.body);
}

ScAudio ScApi::download(const std::string& id, const ScRequest& request, Progress progress) {
  ScAudio out;
  if (!digits(id)) {
    out.error = "not-found";
    return out;
  }
  const bool viaAccount = !request.token.empty();
  attempt(out, request, false, [&](const std::string& cid) {
    const auto list = getJson(api + "/tracks?ids=" + id + "&client_id=" + cid, request);
    const auto& track = list.at(0);
    if (!track.isObject() || idOf(track["id"]) != id) throw Failure{"not-found"};
    if (track["policy"].asString() == "BLOCK") throw Failure{"blocked"};
    const auto& all = track["media"]["transcodings"].items();
    if (all.empty()) throw Failure{"no-stream"};
    std::vector<const Json*> ordered;
    for (const auto& coding : all) if (!encrypted(coding)) ordered.push_back(&coding);
    if (ordered.empty()) throw Failure{"drm"};
    std::stable_sort(ordered.begin(), ordered.end(), [](const Json* a, const Json* b) { return score(*a) < score(*b); });
    const auto& authorization = track["track_authorization"].asString();
    const std::string suffix = authorization.empty() ? std::string{} : "&track_authorization=" + sys::urlEncode(authorization);
    Failure last{"no-stream"};
    for (const Json* chosen : ordered) {
      if (cancelled(request.cancel)) throw Failure{"cancelled"};
      try {
        const auto& endpoint = (*chosen)["url"].asString();
        const auto info = getJson(queryPart(endpoint, cid) + suffix, request, true);
        const auto& stream = info["url"].asString();
        if (!isCdn(stream)) throw Failure{"stream-host"};
        std::string bytes;
        const auto& protocol = (*chosen)["format"]["protocol"].asString();
        if (protocol == "progressive") {
          bytes = binary(stream, request.cancel, audioLimit, progress);
        } else if (protocol == "hls") {
          sys::WebRequest get;
          get.url = stream;
          get.cancel = request.cancel;
          const auto manifest = fetch_(get);
          if (!manifest.ok()) throw Failure{"cdn", manifest.status};
          const auto parts = hlsParts(manifest.body, manifest.url.empty() ? stream : manifest.url);
          if (parts.empty()) throw Failure{"empty-stream"};
          for (size_t i = 0; i < parts.size(); ++i) {
            auto part = binary(parts[i], request.cancel, audioLimit - bytes.size(), {});
            if (part.empty()) throw Failure{"empty-stream"};
            bytes += part;
            if (progress) progress(static_cast<double>(i + 1) / static_cast<double>(parts.size()));
          }
        } else {
          throw Failure{"no-stream"};
        }
        if (bytes.size() < 2048 || bytes.compare(4, 4, "styp") == 0) throw Failure{"empty-stream"};
        if (cancelled(request.cancel)) throw Failure{"cancelled"};
        const bool snippet = track["snipped"].asBool() || (*chosen)["snipped"].asBool();
        out.rights.full = !snippet;
        out.rights.sub = viaAccount && !snippet && (track["monetization_model"].asString() == "SUB_HIGH_TIER" || track["policy"].asString() == "SNIP");
        out.rights.priv = viaAccount && track["sharing"].asString() == "private";
        out.bytes = std::move(bytes);
        return;
      } catch (const Failure& failure) {
        if (cancelled(request.cancel) || failure.code == "cancelled") throw Failure{"cancelled"};
        last = failure;
      }
    }
    if (track["snipped"].asBool()) throw Failure{"subscription"};
    throw last;
  });
  if (!out.ok()) out.bytes.clear();
  return out;
}

}  // namespace omapp
