// The stems cache: names, validity, use and sweeping. No interface state here.
#include "stems/stems_cache.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

#include "om/formats.h"
#include "om/json.h"
#include "om/shadow.h"

namespace omapp {

namespace {

constexpr char kHex[] = "0123456789abcdef";
constexpr std::array<uint32_t, 64> kMd5Shift{
    7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
    5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
    4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
    6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
constexpr std::array<uint32_t, 64> kMd5Table{
    0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
    0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
    0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
    0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
    0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
    0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
    0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
    0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};

uint32_t rotateLeft(uint32_t value, uint32_t count) {
  return (value << count) | (value >> (32 - count));
}

uint32_t littleWord(const uint8_t* bytes) {
  return static_cast<uint32_t>(bytes[0]) | static_cast<uint32_t>(bytes[1]) << 8 |
         static_cast<uint32_t>(bytes[2]) << 16 | static_cast<uint32_t>(bytes[3]) << 24;
}

uint32_t littleWordAt(const std::string& bytes, size_t at) {
  const auto* p = reinterpret_cast<const uint8_t*>(bytes.data()) + at;
  return littleWord(p);
}

bool hashName(const std::string& name) {
  if (name.size() != 12) return false;
  for (const char c : name) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}

std::string sourceMarkName(const std::string& folder) {
  return sys::join(folder, "source.json");
}

// Header and tag information only: the cache never decodes a whole source.
double mediaDuration(const std::string& path) {
  om::DecodeError error = om::DecodeError::None;
  std::string message;
  const std::unique_ptr<om::IAudioFileReader> reader = om::openAudioReader(path, &error, &message);
  if (!reader || reader->sampleRate() <= 0) return -1;
  const int64_t frames = reader->totalFrames();
  return frames > 0 ? static_cast<double>(frames) / reader->sampleRate() : -1;
}

}  // namespace

std::string md5Hex(std::string_view text) {
  std::vector<uint8_t> bytes(text.size());
  if (!text.empty()) std::memcpy(bytes.data(), text.data(), text.size());
  const uint64_t bitLength = static_cast<uint64_t>(text.size()) * 8;
  bytes.push_back(0x80);
  while (bytes.size() % 64 != 56) bytes.push_back(0);
  for (size_t i = 0; i < 8; i++) bytes.push_back(static_cast<uint8_t>(bitLength >> (i * 8)));

  uint32_t a0 = 0x67452301, b0 = 0xefcdab89, c0 = 0x98badcfe, d0 = 0x10325476;
  for (size_t offset = 0; offset < bytes.size(); offset += 64) {
    std::array<uint32_t, 16> words{};
    for (size_t i = 0; i < words.size(); i++) words[i] = littleWord(bytes.data() + offset + i * 4);
    uint32_t a = a0, b = b0, c = c0, d = d0;
    for (uint32_t i = 0; i < 64; i++) {
      uint32_t f = 0, g = 0;
      if (i < 16) {
        f = (b & c) | (~b & d);
        g = i;
      } else if (i < 32) {
        f = (d & b) | (~d & c);
        g = (5 * i + 1) % 16;
      } else if (i < 48) {
        f = b ^ c ^ d;
        g = (3 * i + 5) % 16;
      } else {
        f = c ^ (b | ~d);
        g = (7 * i) % 16;
      }
      const uint32_t previous = d;
      d = c;
      c = b;
      b += rotateLeft(a + f + kMd5Table[i] + words[g], kMd5Shift[i]);
      a = previous;
    }
    a0 += a;
    b0 += b;
    c0 += c;
    d0 += d;
  }

  std::string out;
  out.reserve(32);
  for (const uint32_t word : {a0, b0, c0, d0}) {
    for (size_t i = 0; i < 4; i++) {
      const uint8_t byte = static_cast<uint8_t>(word >> (i * 8));
      out.push_back(kHex[byte >> 4]);
      out.push_back(kHex[byte & 15]);
    }
  }
  return out;
}

std::string stemsHash(std::string_view sourcePath) {
  return md5Hex(sourcePath).substr(0, 12);
}

double wavDuration(const std::string& path) {
  sys::Entry fileInfo;
  if (!sys::info(path, fileInfo) || fileInfo.dir) return -1;
  std::FILE* file = sys::openFile(path);
  if (!file) return -1;
  std::array<char, 4096> buffer{};
  const size_t count = std::fread(buffer.data(), 1, buffer.size(), file);
  std::fclose(file);
  const std::string bytes(buffer.data(), count);
  if (count < 12 || bytes.compare(0, 4, "RIFF") != 0 || bytes.compare(8, 4, "WAVE") != 0) return -1;
  uint32_t rate = 0;
  size_t offset = 12;
  while (offset + 8 <= count) {
    const uint32_t size = littleWordAt(bytes, offset + 4);
    if (bytes.compare(offset, 4, "fmt ") == 0 && offset + 20 <= count) rate = littleWordAt(bytes, offset + 16);
    if (bytes.compare(offset, 4, "data") == 0) {
      const uint64_t dataAt = static_cast<uint64_t>(offset) + 8;
      // A header that promises more samples than the file holds is not a stem.
      if (rate == 0 || size == 0 || dataAt > fileInfo.size || size > fileInfo.size - dataAt) return -1;
      return static_cast<double>(size) / rate;
    }
    const uint64_t next = static_cast<uint64_t>(offset) + 8 + size + (size & 1);
    if (next > static_cast<uint64_t>(count)) break;
    offset = static_cast<size_t>(next);
  }
  return -1;
}

double stemsProgress(const std::string& line, double previous) {
  double found = previous;
  for (size_t percent = line.find('%'); percent != std::string::npos; percent = line.find('%', percent + 1)) {
    size_t end = percent;
    while (end > 0 && (line[end - 1] == ' ' || line[end - 1] == '\t')) end--;
    size_t first = end;
    while (first > 0 && ((line[first - 1] >= '0' && line[first - 1] <= '9') || line[first - 1] == '.')) first--;
    if (first == end) continue;
    const std::string number = line.substr(first, end - first);
    char* after = nullptr;
    const double value = std::strtod(number.c_str(), &after);
    if (!after || *after != '\0' || !std::isfinite(value) || value < 0 || value > 100) continue;
    found = value / 100;
  }
  return found;
}

StemsCache::StemsCache(std::string dataDir, std::string electronOptions)
    : root_(sys::join(dataDir, "stems")),
      legacyRoot_(electronOptions.empty() ? std::string() : sys::join(sys::folderOf(electronOptions), "stems")) {}

std::string StemsCache::folder(const std::string& source) const {
  return sys::join(root_, stemsHash(source));
}

StemSet StemsCache::files(const std::string& folder) const {
  StemSet out;
  out.folder = folder;
  for (size_t i = 0; i < kStemNames.size(); i++) out.paths[i] = sys::join(folder, std::string(kStemNames[i]) + ".wav");
  return out;
}

bool StemsCache::sourceMatches(const sys::Entry& source, uint64_t size, double modifiedMs) {
  if (source.size != size || !std::isfinite(modifiedMs)) return false;
  // FAT32 keeps dates to two seconds and shifts them at daylight-saving changes.
  const double difference = std::fabs(modifiedMs - source.modified * 1000);
  return difference <= 2000 || std::fabs(difference - 3600000) <= 2000;
}

bool StemsCache::valid(const std::string& folder, const std::string& source, const sys::Entry& info, StemSet& out) {
  StemSet set = files(folder);
  for (const std::string& path : set.paths) {
    sys::Entry stem;
    if (!sys::info(path, stem) || stem.dir) return false;
  }

  om::json::Value mark;
  std::string text, parseError;
  const bool hasMark = sys::readFile(sourceMarkName(folder), text, 1u << 20) && om::json::parse(text, mark, &parseError) && mark.isObject();
  if (hasMark && mark.has("size") && !mark["size"].isNull()) {
    const double size = mark["size"].asNumber(-1);
    if (!(size >= 0) || !sourceMatches(info, static_cast<uint64_t>(size), mark["mtimeMs"].asNumber(-1))) return false;
  } else {
    // Older sets have no mark: their length is checked once against the source.
    const double have = wavDuration(set.paths[0]);
    const double want = mediaDuration(source);
    if (have > 0 && want > 0 && std::fabs(have - want) > std::max(3.0, want * 0.03)) return false;
    if (out.readOnly) {
      out = std::move(set);
      out.readOnly = true;
      return true;
    }
    noteUse(folder, info, want > 0 ? want : have);
    out = std::move(set);
    return true;
  }

  if (!out.readOnly) noteUse(folder, info, mark["duration"].asNumber(-1));
  out = std::move(set);
  return true;
}

bool StemsCache::find(const std::string& source, StemSet& out) {
  sys::Entry info;
  if (!sys::info(source, info) || info.dir) return false;
  out = {};
  if (valid(folder(source), source, info, out)) return true;
  if (legacyRoot_.empty()) return false;
  out.readOnly = true;
  StemSet legacy;
  legacy.readOnly = true;
  if (!valid(sys::join(legacyRoot_, stemsHash(source)), source, info, legacy)) return false;
  legacy.readOnly = true;
  out = std::move(legacy);
  return true;
}

void StemsCache::noteUse(const std::string& folder, const sys::Entry& source, double duration) {
  const double now = sys::unixTime() * 1000;
  om::json::Value mark = om::json::Value::object();
  mark.set("size", om::json::Value::number(static_cast<double>(source.size)));
  mark.set("mtimeMs", om::json::Value::number(source.modified * 1000));
  mark.set("duration", duration > 0 ? om::json::Value::number(duration) : om::json::Value::null());
  mark.set("at", om::json::Value::number(now));
  mark.set("used", om::json::Value::number(now));
  sys::writeFile(sourceMarkName(folder), om::json::stringify(mark));
}

void StemsCache::setActive(const std::string& folder, bool active) {
  std::lock_guard lock(m_);
  const auto found = std::find_if(active_.begin(), active_.end(), [&](const std::string& path) { return sys::samePath(path, folder); });
  if (active && found == active_.end()) active_.push_back(folder);
  if (!active && found != active_.end()) active_.erase(found);
}

bool StemsCache::active(const std::string& folder) const {
  std::lock_guard lock(m_);
  return std::any_of(active_.begin(), active_.end(), [&](const std::string& path) { return sys::samePath(path, folder); });
}

std::vector<StemsCache::Item> StemsCache::scan(bool tidy) {
  std::vector<Item> out;
  std::vector<sys::Entry> entries;
  if (!sys::list(root_, entries)) return out;
  for (const sys::Entry& entry : entries) {
    if (!entry.dir) continue;
    if (entry.name.rfind("tmp-", 0) == 0 && hashName(entry.name.substr(4))) {
      if (tidy && !active(sys::join(root_, entry.name.substr(4)))) remove(entry.path);
      continue;
    }
    if (!hashName(entry.name) || active(entry.path)) continue;
    uint64_t bytes = 0;
    double made = 0;
    bool complete = true;
    for (const std::string_view name : kStemNames) {
      sys::Entry stem;
      if (!sys::info(sys::join(entry.path, std::string(name) + ".wav"), stem) || stem.dir) {
        complete = false;
        continue;
      }
      bytes += stem.size;
      made = std::max(made, stem.modified);
    }
    if (!complete) {
      if (tidy) remove(entry.path);
      continue;
    }
    double used = made;
    om::json::Value mark;
    std::string text, parseError;
    if (sys::readFile(sourceMarkName(entry.path), text, 1u << 20) && om::json::parse(text, mark, &parseError) && mark.isObject()) {
      used = std::max(used, mark["used"].asNumber(0) / 1000);
    }
    out.push_back({entry.path, bytes, used});
  }
  return out;
}

StemsUsage StemsCache::usage(bool tidy) {
  StemsUsage out;
  for (const Item& item : scan(tidy)) {
    out.bytes += item.bytes;
    out.tracks++;
  }
  return out;
}

StemsUsage StemsCache::prune(double capGb, bool keepRecent) {
  const double gb = std::isfinite(capGb) && capGb > 0 ? capGb : kStemsDefaultGb;
  const double cap = gb * 1024.0 * 1024.0 * 1024.0;
  std::vector<Item> sets = scan(true);
  std::sort(sets.begin(), sets.end(), [](const Item& a, const Item& b) { return a.used < b.used; });
  uint64_t bytes = 0;
  for (const Item& item : sets) bytes += item.bytes;
  int left = static_cast<int>(sets.size());
  const double now = sys::unixTime();
  for (const Item& item : sets) {
    if (static_cast<double>(bytes) <= cap) break;
    if (active(item.folder) || (keepRecent && now - item.used < kStemsRecentSeconds)) continue;
    remove(item.folder);
    if (sys::exists(item.folder)) continue;
    bytes -= item.bytes;
    left--;
  }
  return {bytes, left};
}

void StemsCache::clear() {
  for (const Item& item : scan(true)) {
    if (!active(item.folder)) remove(item.folder);
  }
}

void StemsCache::moved(const std::string& from, const std::string& to) {
  const std::string source = folder(from), target = folder(to);
  if (sys::samePath(source, target) || active(source) || !sys::exists(source) || sys::exists(target)) return;
  sys::moveFile(source, target);
}

void StemsCache::remove(const std::string& folder) {
  // Not to the recycle bin: gigabytes there would free nothing.
  if (sys::within(folder, root_) && !sys::samePath(folder, root_)) sys::removeTree(folder);
}

}  // namespace omapp
