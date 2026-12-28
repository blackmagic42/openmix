// Temporary SoundCloud playback copies. No network calls under the cache lock.
#include "cloud/sc_cache.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <utility>

#include "sys/sys.h"

namespace omapp {
namespace {

// ---- File names shared with the Electron version ----

bool decimal(std::string_view value) {
  return !value.empty() && value.find_first_not_of("0123456789") == std::string_view::npos;
}

bool hexName(std::string_view value) {
  return !value.empty() && value.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

std::string copyId(std::string_view base) {
  const size_t dot = base.find('.');
  const auto id = base.substr(0, dot);
  if (!decimal(id)) return {};
  if (dot != std::string_view::npos && (base.size() - dot != 13 || !hexName(base.substr(dot + 1)))) return {};
  return std::string(id);
}

std::string metadata(const std::string& path) {
  return path.substr(0, path.size() - 4) + ".json";
}

std::string padded(std::string_view text, bool little) {
  std::string bytes(text);
  bytes.push_back(static_cast<char>(0x80));
  while (bytes.size() % 64 != 56) bytes.push_back('\0');
  const uint64_t bits = static_cast<uint64_t>(text.size()) * 8;
  for (int i = 0; i < 8; ++i) bytes.push_back(static_cast<char>((bits >> (8 * (little ? i : 7 - i))) & 255u));
  return bytes;
}

uint32_t word(const char* data, bool little) {
  uint32_t result = 0;
  for (int i = 0; i < 4; ++i) result = (result << 8) | static_cast<unsigned char>(data[little ? 3 - i : i]);
  return result;
}

std::string firstSix(uint32_t a, uint32_t b, bool little) {
  constexpr char digits[] = "0123456789abcdef";
  std::string result;
  for (int i = 0; i < 6; ++i) {
    const int index = i % 4;
    const uint32_t byte = ((i < 4 ? a : b) >> (8 * (little ? index : 3 - index))) & 255u;
    result += digits[byte >> 4];
    result += digits[byte & 15u];
  }
  return result;
}

std::filesystem::path utfPath(std::string_view value) {
  std::u8string text;
  text.reserve(value.size());
  for (const char ch : value) text.push_back(static_cast<char8_t>(static_cast<unsigned char>(ch)));
  return std::filesystem::path(text);
}

bool realFolder(const std::string& path) {
  std::error_code ec;
  return std::filesystem::is_directory(std::filesystem::symlink_status(utfPath(path), ec)) && !ec;
}

void dropSet(const std::string& root, const std::string& name) {
  if (!realFolder(root)) return;
  const auto dir = sys::join(root, name);
  if (!realFolder(dir)) return;
  std::error_code ec;
  std::filesystem::remove_all(utfPath(dir), ec);
}

std::set<std::string> basesOf(const std::vector<sys::Entry>& entries) {
  std::set<std::string> bases;
  for (const auto& entry : entries) {
    if (entry.dir || (!entry.name.ends_with(".mp3") && !entry.name.ends_with(".json"))) continue;
    const auto base = sys::withoutExtension(entry.name);
    if (!copyId(base).empty()) bases.insert(base);
  }
  return bases;
}

}  // namespace

// SHA-256 of the account key, first 12 hex digits. Only used for file names.
std::string ScCache::tag(std::string_view key) {
  constexpr uint32_t constants[] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
  };
  uint32_t state[] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
  const auto bytes = padded(key, false);
  for (size_t off = 0; off < bytes.size(); off += 64) {
    uint32_t w[64]{};
    for (size_t i = 0; i < 16; ++i) w[i] = word(bytes.data() + off + 4 * i, false);
    for (size_t i = 16; i < 64; ++i) {
      const uint32_t x = w[i - 15], y = w[i - 2];
      w[i] = w[i - 16] + (std::rotr(x, 7) ^ std::rotr(x, 18) ^ (x >> 3)) + w[i - 7]
           + (std::rotr(y, 17) ^ std::rotr(y, 19) ^ (y >> 10));
    }
    auto [a, b, c, d, e, f, g, h] = state;
    for (size_t i = 0; i < 64; ++i) {
      const uint32_t t = h + (std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25)) + ((e & f) ^ (~e & g)) + constants[i] + w[i];
      const uint32_t u = (std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
      h = g;
      g = f;
      f = e;
      e = d + t;
      d = c;
      c = b;
      b = a;
      a = t + u;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
  }
  return firstSix(state[0], state[1], false);
}

// Older sets were named from the MD5 of the exact UTF-8 path, separators included.
std::string ScCache::stemsHash(std::string_view path) {
  constexpr uint32_t constants[] = {
    0xd76aa478u, 0xe8c7b756u, 0x242070dbu, 0xc1bdceeeu, 0xf57c0fafu, 0x4787c62au, 0xa8304613u, 0xfd469501u,
    0x698098d8u, 0x8b44f7afu, 0xffff5bb1u, 0x895cd7beu, 0x6b901122u, 0xfd987193u, 0xa679438eu, 0x49b40821u,
    0xf61e2562u, 0xc040b340u, 0x265e5a51u, 0xe9b6c7aau, 0xd62f105du, 0x02441453u, 0xd8a1e681u, 0xe7d3fbc8u,
    0x21e1cde6u, 0xc33707d6u, 0xf4d50d87u, 0x455a14edu, 0xa9e3e905u, 0xfcefa3f8u, 0x676f02d9u, 0x8d2a4c8au,
    0xfffa3942u, 0x8771f681u, 0x6d9d6122u, 0xfde5380cu, 0xa4beea44u, 0x4bdecfa9u, 0xf6bb4b60u, 0xbebfbc70u,
    0x289b7ec6u, 0xeaa127fau, 0xd4ef3085u, 0x04881d05u, 0xd9d4d039u, 0xe6db99e5u, 0x1fa27cf8u, 0xc4ac5665u,
    0xf4292244u, 0x432aff97u, 0xab9423a7u, 0xfc93a039u, 0x655b59c3u, 0x8f0ccc92u, 0xffeff47du, 0x85845dd1u,
    0x6fa87e4fu, 0xfe2ce6e0u, 0xa3014314u, 0x4e0811a1u, 0xf7537e82u, 0xbd3af235u, 0x2ad7d2bbu, 0xeb86d391u
  };
  constexpr int shifts[] = {7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21};
  uint32_t state[] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u};
  const auto bytes = padded(path, true);
  for (size_t off = 0; off < bytes.size(); off += 64) {
    auto [a, b, c, d] = state;
    for (size_t i = 0; i < 64; ++i) {
      uint32_t f = 0;
      size_t index = 0;
      if (i < 16) {
        f = (b & c) | (~b & d);
        index = i;
      } else if (i < 32) {
        f = (d & b) | (~d & c);
        index = (5 * i + 1) % 16;
      } else if (i < 48) {
        f = b ^ c ^ d;
        index = (3 * i + 5) % 16;
      } else {
        f = c ^ (b | ~d);
        index = (7 * i) % 16;
      }
      const uint32_t x = a + f + constants[i] + word(bytes.data() + off + 4 * index, true);
      a = d;
      d = c;
      c = b;
      b += std::rotl(x, shifts[4 * (i / 16) + i % 4]);
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
  }
  return firstSix(state[0], state[1], true);
}

// ---- Marks and rights ----

ScCache::ScCache(const std::string& dataDir)
    : dir_(sys::join(dataDir, "sc-cache")), stems_(sys::join(dataDir, "stems")), oldStems_(sys::join(dir_, "stems")) {}

std::string ScCache::pathOf(const std::string& id, const std::string& key) const {
  return sys::join(dir_, id + (key.empty() ? std::string{} : "." + tag(key)) + ".mp3");
}

bool ScCache::usable(const ScRights& rights, std::string_view mark, std::string_view key) {
  if (rights.full && !rights.sub && !rights.priv) return true;
  return !mark.empty() && mark == key;
}

bool ScCache::read(const std::string& path, Mark& mark) const {
  sys::Entry file;
  if (!sys::info(path, file) || file.dir || file.size == 0) return false;
  std::string text, error;
  Json data;
  if (!sys::readFile(metadata(path), text, 65536) || !om::json::parse(text, data, &error) || !data.isObject()) return false;
  if (!data["full"].isBool() || (data.has("sub") && !data["sub"].isBool()) || (data.has("priv") && !data["priv"].isBool())) return false;
  if (data.has("bytes") && data["bytes"].asNumber(-1) != static_cast<double>(file.size)) return false;
  Mark result;
  result.rights = {data["full"].asBool(), data["sub"].asBool(), data["priv"].asBool()};
  result.account = data["acct"].asString();
  if ((!result.rights.full || result.rights.sub || result.rights.priv) && result.account.empty()) return false;
  if ((result.rights.sub || result.rights.priv) && result.account == "anonyme") return false;
  result.at = data["at"].asNumber(0);
  if (!(result.at > 0) || !std::isfinite(result.at)) result.at = file.modified * 1000.0;
  result.used = data["used"].asNumber(0);
  if (!std::isfinite(result.used)) result.used = 0;
  result.bytes = file.size;
  // Old fMP4 copies missing the initialization segment cannot be decoded.
  auto* input = sys::openFile(path);
  if (!input) return false;
  char head[8]{};
  const size_t count = std::fread(head, 1, sizeof(head), input);
  std::fclose(input);
  if (count != sizeof(head) || std::string_view(head + 4, 4) == "styp") return false;
  mark = std::move(result);
  return true;
}

bool ScCache::write(const std::string& path, const Mark& mark) const {
  Json data = Json::object();
  data.set("full", Json::boolean(mark.rights.full));
  data.set("bytes", Json::number(static_cast<double>(mark.bytes)));
  data.set("at", Json::number(mark.at));
  if (mark.used > 0) data.set("used", Json::number(mark.used));
  if (!mark.account.empty()) data.set("acct", Json::string(mark.account));
  if (mark.rights.sub) data.set("sub", Json::boolean(true));
  if (mark.rights.priv) data.set("priv", Json::boolean(true));
  return sys::writeFile(metadata(path), om::json::stringify(data));
}

void ScCache::touch(const std::string& path, Mark& mark, bool persist) {
  mark.used = sys::unixTime() * 1000.0;
  used_[path] = mark.used;
  if (mark.rights.sub) session_.insert(path);
  if (persist) write(path, mark);
}

void ScCache::drop(const std::string& path) {
  sys::removeFile(metadata(path));
  sys::removeFile(path);
  dropSet(stems_, stemsHash(path));
  dropSet(oldStems_, stemsHash(path));
  used_.erase(path);
  session_.erase(path);
}

// ---- Playback ----

void ScCache::begin(const std::string& id) {
  std::lock_guard lock(mutex_);
  if (decimal(id)) ++loading_[id];
}

void ScCache::end(const std::string& id) {
  std::lock_guard lock(mutex_);
  const auto it = loading_.find(id);
  if (it != loading_.end() && --it->second == 0) loading_.erase(it);
}

ScCopy ScCache::lookup(const std::string& id, const std::string& key, const std::string& own, bool noteUse) {
  if (!decimal(id) || key.empty() || removed_.contains(key) || removed_.contains(own)) return {};
  std::vector<std::string> paths{pathOf(id), pathOf(id, key)};
  if (!own.empty() && own != key) paths.push_back(pathOf(id, own));
  ScCopy result;
  Mark selected;
  for (const auto& path : paths) {
    Mark mark;
    if (!read(path, mark)) continue;
    if (mark.rights.sub && !session_.contains(path)) continue;
    const bool allowed = usable(mark.rights, mark.account, key);
    // An expired account can still use its own full copy. A preview must
    // match the current request, as a new account may get the whole track.
    if (mark.rights.full) {
      if (!allowed && (own.empty() || own != mark.account)) continue;
      result = {path, mark.rights};
      selected = mark;
      break;
    }
    if (!result.found() && allowed) {
      result = {path, mark.rights};
      selected = mark;
    }
  }
  if (result.found() && noteUse) touch(result.path, selected, true);
  return result;
}

ScCopy ScCache::find(const std::string& id, const std::string& key, const std::string& own, bool noteUse) {
  std::lock_guard lock(mutex_);
  if (!realFolder(dir_)) return {};
  return lookup(id, key, own, noteUse);
}

ScCopy ScCache::store(const std::string& id, const std::string& key, const std::string& own,
                      const ScAudio& audio, const sys::CancelFlag& cancel) {
  std::lock_guard lock(mutex_);
  const auto gone = [&] { return (cancel && cancel->load()) || removed_.contains(key) || removed_.contains(own); };
  if (gone() || !decimal(id) || key.empty() || !audio.ok() || audio.bytes.size() < 2048 || audio.bytes.compare(4, 4, "styp") == 0) return {};
  if ((audio.rights.sub || audio.rights.priv) && (!key.starts_with("id:") || key.size() <= 3)) return {};
  if (!realFolder(dir_)) {
    sys::makeDirs(dir_);
    if (!realFolder(dir_)) return {};
  }
  // A second deck may have finished the same request during the download.
  const auto hit = lookup(id, key, own, false);
  if (hit.found() && (hit.rights.full || !audio.rights.full)) {
    Mark current;
    if (!read(hit.path, current)) return {};
    touch(hit.path, current, sys::unixTime() * 1000.0 - current.at > 60000.0);
    return hit;
  }
  const auto shared = pathOf(id);
  Mark previous;
  const bool restricted = audio.rights.sub || audio.rights.priv;
  const bool useShared = audio.rights.full && (!read(shared, previous) || (!previous.rights.full && !restricted));
  const auto path = useShared ? shared : pathOf(id, key);
  Mark mark;
  mark.rights = audio.rights;
  mark.bytes = static_cast<uint64_t>(audio.bytes.size());
  mark.at = sys::unixTime() * 1000.0;
  if (!useShared || restricted || !mark.rights.full) mark.account = key;
  if (gone()) return {};
  // The old mark must never describe new bytes. writeFile replaces atomically.
  const auto meta = metadata(path);
  if (sys::exists(meta) && !sys::removeFile(meta)) return {};
  if (!sys::writeFile(path, audio.bytes)) return {};
  dropSet(stems_, stemsHash(path));
  if (gone() || !write(path, mark) || gone()) {
    drop(path);
    return {};
  }
  touch(path, mark, false);
  return {path, mark.rights};
}

// ---- Account removal and startup repair ----

void ScCache::forget(const std::string& accountId, const std::string& name) {
  if (accountId.empty()) return;
  std::lock_guard lock(mutex_);
  const auto key = "id:" + accountId;
  removed_.insert(key);
  std::vector<sys::Entry> entries;
  if (!realFolder(dir_) || !sys::list(dir_, entries)) return;
  for (const auto& base : basesOf(entries)) {
    const auto path = sys::join(dir_, base + ".mp3");
    Mark mark;
    if (!read(path, mark) || (mark.account != key && (name.empty() || mark.account != "u:" + name))) continue;
    if (base.find('.') != std::string::npos || !mark.rights.full || mark.rights.sub || mark.rights.priv) {
      drop(path);
    } else {
      mark.account.clear();
      write(path, mark);
    }
  }
}

void ScCache::welcome(const std::string& accountId) {
  std::lock_guard lock(mutex_);
  removed_.erase("id:" + accountId);
}

void ScCache::startup(const std::map<std::string, std::string>& idsByName) {
  std::lock_guard lock(mutex_);
  std::vector<sys::Entry> entries;
  if (!realFolder(dir_) || !sys::list(dir_, entries)) return;
  for (const auto& base : basesOf(entries)) {
    const auto path = sys::join(dir_, base + ".mp3");
    const auto hash = stemsHash(path);
    const auto old = sys::join(oldStems_, hash);
    if (realFolder(oldStems_) && realFolder(old) && sys::exists(path)) {
      sys::makeDirs(stems_);
      if (realFolder(stems_)) sys::moveFile(old, sys::join(stems_, hash));
    }
    Mark mark;
    if (!read(path, mark) || !mark.account.starts_with("u:")) continue;
    const auto it = idsByName.find(mark.account.substr(2));
    if (mark.rights.full && !mark.rights.sub && !mark.rights.priv) {
      mark.account.clear();
    } else if (it != idsByName.end() && !it->second.empty()) {
      mark.account = "id:" + it->second;
    } else {
      drop(path);
      continue;
    }
    write(path, mark);
  }
  maintain(true, false, maxBytes);
}

// ---- Age, size and session limits ----

ScUsage ScCache::maintain(bool starting, bool all, uint64_t cap) {
  ScUsage result;
  std::vector<sys::Entry> entries;
  if (!realFolder(dir_) || !sys::list(dir_, entries)) return result;
  const double now = sys::unixTime() * 1000.0;
  for (const auto& entry : entries) {
    if (entry.dir || !entry.name.ends_with(".part")) continue;
    const auto stem = sys::withoutExtension(entry.name);
    const size_t sep = stem.find(".mp3.");
    if (sep == std::string::npos || !hexName(std::string_view(stem).substr(sep + 5))) continue;
    const auto id = copyId(std::string_view(stem).substr(0, sep));
    if (id.empty() || loading_.contains(id)) continue;
    if ((starting || all || now - entry.modified * 1000.0 > 3600000.0) && sys::removeFile(entry.path)) result.freed += entry.size;
  }
  struct Copy {
    std::string path;
    uint64_t bytes;
    double used;
  };
  std::vector<Copy> kept;
  std::set<std::string> live;
  for (const auto& base : basesOf(entries)) {
    const auto path = sys::join(dir_, base + ".mp3");
    if (loading_.contains(copyId(base))) {
      live.insert(stemsHash(path));
      continue;
    }
    Mark mark;
    const bool valid = read(path, mark);
    const auto it = used_.find(path);
    const double last = (std::max)({mark.at, mark.used, it == used_.end() ? 0.0 : it->second});
    const bool old = now - mark.at > maxAge && now - last >= recent;
    if (all || !valid || (starting && mark.rights.sub && !session_.contains(path)) || old) {
      sys::Entry file;
      const bool existed = sys::info(path, file);
      drop(path);
      if (existed && !sys::exists(path)) result.freed += file.size;
      continue;
    }
    kept.push_back({path, mark.bytes, last});
    result.bytes += mark.bytes;
  }
  std::stable_sort(kept.begin(), kept.end(), [](const Copy& a, const Copy& b) { return a.used < b.used; });
  for (const auto& copy : kept) {
    // A deck may still hold a recently used copy, even over the cap.
    if (result.bytes > cap && now - copy.used >= recent) {
      drop(copy.path);
      if (!sys::exists(copy.path)) {
        result.bytes -= copy.bytes;
        result.freed += copy.bytes;
        continue;
      }
    }
    ++result.tracks;
    live.insert(stemsHash(copy.path));
  }
  std::vector<sys::Entry> sets;
  if (realFolder(oldStems_) && sys::list(oldStems_, sets)) {  // the other one holds the stems of every track
    for (const auto& entry : sets) {
      if (!entry.dir) continue;
      const bool temporary = entry.name.starts_with("tmp-");
      if (temporary && !starting) continue;
      const auto hash = temporary ? entry.name.substr(4) : entry.name;
      if (hash.size() == 12 && hexName(hash) && !live.contains(hash)) dropSet(oldStems_, entry.name);
    }
  }
  return result;
}

ScUsage ScCache::sweep(bool all, uint64_t cap) {
  std::lock_guard lock(mutex_);
  return maintain(false, all, cap);
}

ScUsage ScCache::usage() {
  std::lock_guard lock(mutex_);
  ScUsage result;
  std::vector<sys::Entry> entries;
  if (!realFolder(dir_) || !sys::list(dir_, entries)) return result;
  // The settings count stems separately, including those of SoundCloud.
  for (const auto& entry : entries) {
    if (entry.dir) continue;
    result.bytes += entry.size;
    if (sys::extension(entry.path) == "mp3") ++result.tracks;
  }
  return result;
}

void ScCache::purgeSession() {
  std::lock_guard lock(mutex_);
  if (!realFolder(dir_)) return;
  const auto paths = session_;
  for (const auto& path : paths) drop(path);
}

}  // namespace omapp
