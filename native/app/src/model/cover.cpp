#include "model/cover.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string_view>

#include "sys/sys.h"

namespace omapp {
namespace {

constexpr uint64_t kMaxTag = 32u << 20;

// Every read is checked: a damaged file only has no picture.
class In {
 public:
  explicit In(const std::string& path) : f_(sys::openFile(path)) {
    if (f_ && _fseeki64(f_.get(), 0, SEEK_END) == 0) size_ = static_cast<uint64_t>(std::max<long long>(0, _ftelli64(f_.get())));
  }
  uint64_t size() const { return size_; }
  // "" when it is not all there.
  std::string read(uint64_t at, uint64_t n) {
    std::string s;
    if (!f_ || n > kMaxTag || at > size_ || n > size_ - at || _fseeki64(f_.get(), static_cast<long long>(at), SEEK_SET) != 0) return s;
    s.resize(static_cast<size_t>(n));
    if (std::fread(s.data(), 1, s.size(), f_.get()) != s.size()) s.clear();
    return s;
  }

 private:
  struct Close {
    void operator()(std::FILE* f) const { std::fclose(f); }
  };
  std::unique_ptr<std::FILE, Close> f_;
  uint64_t size_ = 0;
};

uint8_t byte(std::string_view s, size_t i) { return i < s.size() ? static_cast<uint8_t>(s[i]) : 0; }
uint32_t be32(std::string_view s, size_t i) {
  return static_cast<uint32_t>(byte(s, i)) << 24 | static_cast<uint32_t>(byte(s, i + 1)) << 16 | static_cast<uint32_t>(byte(s, i + 2)) << 8 | byte(s, i + 3);
}
uint32_t le32(std::string_view s, size_t i) {
  return static_cast<uint32_t>(byte(s, i + 3)) << 24 | static_cast<uint32_t>(byte(s, i + 2)) << 16 | static_cast<uint32_t>(byte(s, i + 1)) << 8 | byte(s, i);
}
uint32_t safe32(std::string_view s, size_t i) {  // 7 bits per byte
  return static_cast<uint32_t>(byte(s, i) & 0x7f) << 21 | static_cast<uint32_t>(byte(s, i + 1) & 0x7f) << 14 | static_cast<uint32_t>(byte(s, i + 2) & 0x7f) << 7 |
         (byte(s, i + 3) & 0x7f);
}

// ff 00 -> ff
std::string synchronised(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); i++) {
    out += s[i];
    if (byte(s, i) == 0xff && i + 1 < s.size() && byte(s, i + 1) == 0) i++;
  }
  return out;
}

// The picture of an ID3v2 tag that starts `s`: the front cover, else the first one.
std::string fromId3(std::string_view s) {
  if (s.size() < 10 || s.substr(0, 3) != "ID3") return {};
  const int major = byte(s, 3), flags = byte(s, 5);
  std::string whole;
  s = s.substr(10, safe32(s, 6));
  if ((flags & 0x80) && major < 4) s = whole = synchronised(s);
  size_t at = 0;
  if ((flags & 0x40) && major >= 3) at = major == 3 ? size_t{be32(s, 0)} + 4 : safe32(s, 0);
  const size_t idSize = major == 2 ? 3 : 4, head = major == 2 ? 6 : 10;
  std::string best;
  while (at + head <= s.size() && s[at] != 0) {
    const std::string_view id = s.substr(at, idSize);
    const size_t size = major == 2   ? static_cast<size_t>(be32(s, at + 2) & 0xffffff)
                        : major == 3 ? be32(s, at + 4)
                                     : safe32(s, at + 4);
    const int frameFlags = major == 2 ? 0 : byte(s, at + 9);
    at += head;
    if (size > s.size() - at) break;
    std::string_view f = s.substr(at, size);
    at += size;
    if (id != "APIC" && id != "PIC") continue;
    std::string own;
    if (major == 4) {
      if (frameFlags & 0x0c) continue;  // compressed or ciphered
      if (frameFlags & 0x01) f = f.substr(std::min<size_t>(4, f.size()));
      if (frameFlags & 0x02) f = own = synchronised(f);
    } else if (major == 3 && (frameFlags & 0xc0)) {
      continue;
    }
    // encoding, type of the image, kind of picture, description, image
    const int encoding = byte(f, 0);
    size_t p = 1;
    if (major == 2) {
      p += 3;
    } else {
      const size_t end = f.find('\0', p);
      if (end == std::string_view::npos) continue;
      p = end + 1;
    }
    const int kind = byte(f, p++);
    if (encoding == 1 || encoding == 2) {
      while (p + 1 < f.size() && (f[p] != 0 || f[p + 1] != 0)) p += 2;
      p += 2;
    } else {
      const size_t end = f.find('\0', p);
      if (end == std::string_view::npos) continue;
      p = end + 1;
    }
    if (p >= f.size()) continue;
    if (kind == 3) return std::string(f.substr(p));
    if (best.empty()) best = f.substr(p);
  }
  return best;
}

std::string id3At(In& in, uint64_t at) {
  const std::string head = in.read(at, 10);
  return head.size() == 10 && head.compare(0, 3, "ID3") == 0 ? fromId3(in.read(at, uint64_t{10} + safe32(head, 6))) : std::string();
}

std::string fromFlac(In& in, uint64_t at) {
  std::string best;
  for (at += 4;;) {
    const std::string head = in.read(at, 4);
    if (head.empty()) return best;
    const uint32_t size = be32(head, 0) & 0xffffff;
    if ((byte(head, 0) & 0x7f) == 6) {
      const std::string b = in.read(at + 4, size);
      const uint64_t mime = be32(b, 4), text = be32(b, static_cast<size_t>(std::min<uint64_t>(8 + mime, b.size()))), start = 8 + mime + 4 + text + 16;
      if (start + 4 <= b.size()) {
        const uint32_t n = be32(b, static_cast<size_t>(start));
        const std::string image = b.substr(static_cast<size_t>(start) + 4, n);
        if (be32(b, 0) == 3) return image;
        if (best.empty()) best = image;
      }
    }
    if (byte(head, 0) & 0x80) return best;
    at += 4 + uint64_t{size};
  }
}

// Chunks of a RIFF or an IFF file.
std::string fromChunks(In& in, bool little) {
  for (uint64_t at = 12; at + 8 <= in.size();) {
    const std::string head = in.read(at, 8);
    if (head.empty()) return {};
    const uint32_t size = little ? le32(head, 4) : be32(head, 4);
    if (head.compare(0, 4, "id3 ") == 0 || head.compare(0, 4, "ID3 ") == 0) return id3At(in, at + 8);
    at += 8 + uint64_t{size} + (size & 1);
  }
  return {};
}

// Goes down the boxes of an MP4 file.
std::string fromMp4(In& in, uint64_t at, uint64_t end, const char* const* path) {
  for (int boxes = 0; at + 8 <= end && boxes < 4096; boxes++) {
    const std::string head = in.read(at, 16 <= end - at ? 16 : 8);
    if (head.empty()) return {};
    uint64_t size = be32(head, 0), skip = 8;
    if (size == 1 && head.size() == 16) size = static_cast<uint64_t>(be32(head, 8)) << 32 | be32(head, 12), skip = 16;
    if (size == 0) size = end - at;
    if (size < skip || size > end - at) return {};
    if (head.compare(4, 4, *path) == 0) {
      uint64_t inside = at + skip;
      if (std::strcmp(*path, "meta") == 0) inside += 4;
      if (std::strcmp(*path, "data") == 0) return size > skip + 8 ? in.read(inside + 8, size - skip - 8) : std::string();
      return fromMp4(in, inside, at + size, path + 1);
    }
    at += size;
  }
  return {};
}

}  // namespace

std::string readCover(const std::string& path) {
  In in(path);
  const std::string head = in.read(0, 12);
  if (head.empty()) return {};
  const auto is = [&](size_t at, const char* s) { return head.compare(at, 4, s) == 0; };
  if (is(0, "RIFF")) return fromChunks(in, true);
  if (is(0, "FORM")) return fromChunks(in, false);
  if (is(0, "fLaC")) return fromFlac(in, 0);
  if (is(4, "ftyp")) {
    static const char* const kPath[] = {"moov", "udta", "meta", "ilst", "covr", "data"};
    return fromMp4(in, 0, in.size(), kPath);
  }
  if (head.compare(0, 3, "ID3") == 0) {
    if (std::string image = id3At(in, 0); !image.empty()) return image;
    const uint64_t after = uint64_t{10} + safe32(head, 6);
    if (in.read(after, 4) == "fLaC") return fromFlac(in, after);
  }
  return {};
}

}  // namespace omapp
