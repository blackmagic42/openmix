#include "model/rekordbox.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdlib>

namespace omapp::rekordbox {
namespace {

void appendUtf8(std::string& out, uint32_t c) {
  if (c < 0x80) {
    out += static_cast<char>(c);
  } else if (c < 0x800) {
    out += static_cast<char>(0xC0 | c >> 6);
    out += static_cast<char>(0x80 | (c & 0x3F));
  } else if (c < 0x10000) {
    out += static_cast<char>(0xE0 | c >> 12);
    out += static_cast<char>(0x80 | (c >> 6 & 0x3F));
    out += static_cast<char>(0x80 | (c & 0x3F));
  } else if (c < 0x110000) {
    out += static_cast<char>(0xF0 | c >> 18);
    out += static_cast<char>(0x80 | (c >> 12 & 0x3F));
    out += static_cast<char>(0x80 | (c >> 6 & 0x3F));
    out += static_cast<char>(0x80 | (c & 0x3F));
  }
}

// ---- XML ----------------------------------------------------------------------------

std::string decoded(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); i++) {
    const size_t end = s[i] == '&' ? s.find(';', i) : std::string_view::npos;
    if (end == std::string_view::npos || end - i > 10) {
      out += s[i];
      continue;
    }
    const std::string_view name = s.substr(i + 1, end - i - 1);
    if (name == "amp") out += '&';
    else if (name == "lt") out += '<';
    else if (name == "gt") out += '>';
    else if (name == "quot") out += '"';
    else if (name == "apos") out += '\'';
    else if (name.size() > 1 && name[0] == '#') {
      const bool hex = name[1] == 'x' || name[1] == 'X';
      const std::string_view digits = name.substr(hex ? 2 : 1);
      uint32_t c = 0;
      if (std::from_chars(digits.data(), digits.data() + digits.size(), c, hex ? 16 : 10).ec == std::errc()) appendUtf8(out, c);
    } else {
      out += s[i];
      continue;
    }
    i = end;
  }
  return out;
}

struct Tag {
  std::string_view name;  // without "/"
  std::string_view inside;
  bool closing = false, alone = false;  // </a>, <a/>

  std::string attribute(std::string_view wanted) const {
    for (size_t i = 0; i < inside.size();) {
      const size_t start = inside.find_first_not_of(" \t\r\n", i);
      if (start == std::string_view::npos) break;
      const size_t equal = inside.find('=', start);
      if (equal == std::string_view::npos) break;
      const size_t open = inside.find_first_of("\"'", equal);
      if (open == std::string_view::npos) break;
      const size_t close = inside.find(inside[open], open + 1);
      if (close == std::string_view::npos) break;
      std::string_view key = inside.substr(start, equal - start);
      while (!key.empty() && static_cast<unsigned char>(key.back()) <= ' ') key.remove_suffix(1);
      if (key == wanted) return decoded(inside.substr(open + 1, close - open - 1));
      i = close + 1;
    }
    return {};
  }
};

// The next element from `at`; comments and declarations are skipped.
bool nextTag(std::string_view text, size_t& at, Tag& t) {
  for (;;) {
    at = text.find('<', at);
    if (at == std::string_view::npos || at + 1 >= text.size()) return false;
    if (text.compare(at, 4, "<!--") == 0) {
      const size_t end = text.find("-->", at);
      if (end == std::string_view::npos) return false;
      at = end + 3;
      continue;
    }
    // The end of the tag is the first ">" outside the quotes.
    size_t end = at + 1;
    for (char quote = 0; end < text.size() && (quote || text[end] != '>'); end++) {
      if (quote ? text[end] == quote : text[end] == '"' || text[end] == '\'') quote = quote ? '\0' : text[end];
    }
    if (end >= text.size()) return false;
    std::string_view body = text.substr(at + 1, end - at - 1);
    at = end + 1;
    if (body.empty() || body[0] == '?' || body[0] == '!') continue;
    t = {};
    if (body[0] == '/') {
      t.closing = true;
      body.remove_prefix(1);
    } else if (body.back() == '/') {
      t.alone = true;
      body.remove_suffix(1);
    }
    const size_t space = std::min(body.find_first_of(" \t\r\n"), body.size());
    t.name = body.substr(0, space);
    t.inside = body.substr(space);
    return true;
  }
}

double number(const std::string& s) { return std::strtod(s.c_str(), nullptr); }

// "file://localhost/C:/Music/a%20b.mp3"; "" for anything that is not a file of this disk.
std::string pathOf(std::string_view url) {
  constexpr std::string_view kFile = "file://localhost/";
  if (url.substr(0, kFile.size()) != kFile) return {};
  url.remove_prefix(kFile.size());
  std::string out;
  for (size_t i = 0; i < url.size(); i++) {
    unsigned code = 0;
    if (url[i] == '%' && i + 2 < url.size() && std::from_chars(url.data() + i + 1, url.data() + i + 3, code, 16).ptr == url.data() + i + 3) {
      out += static_cast<char>(code);
      i += 2;
    } else {
      out += url[i] == '/' ? '\\' : url[i];
    }
  }
  return out;
}

// ---- ANLZ ---------------------------------------------------------------------------

uint32_t be(std::string_view s, size_t at, int bytes) {
  uint32_t v = 0;
  for (int i = 0; i < bytes; i++) v = v << 8 | (at + static_cast<size_t>(i) < s.size() ? static_cast<uint8_t>(s[at + static_cast<size_t>(i)]) : 0u);
  return v;
}

std::string fromUtf16(std::string_view s) {
  std::string out;
  for (size_t i = 0; i + 1 < s.size(); i += 2) {
    uint32_t c = be(s, i, 2);
    if (c == 0) break;
    if (c >= 0xD800 && c < 0xDC00 && i + 3 < s.size()) {
      c = 0x10000 + ((c - 0xD800) << 10) + (be(s, i + 2, 2) - 0xDC00);
      i += 2;
    }
    appendUtf8(out, c);
  }
  return out;
}

}  // namespace

bool readXml(std::string_view text, const std::string& untitled, Collection& out) {
  bool ours = false;
  struct Node {
    std::string prefix;  // of what is inside
    bool playlist = false;
  };
  std::vector<Node> nodes;  // open <NODE>
  XmlPlaylist current;
  size_t at = 0;
  for (Tag t; nextTag(text, at, t);) {
    if (t.name == "DJ_PLAYLISTS") {
      ours = true;
    } else if (t.name == "TRACK" && !t.closing) {
      if (!nodes.empty()) {
        if (nodes.back().playlist) current.tracks.push_back(t.attribute("Key"));
        continue;
      }
      const std::string id = t.attribute("TrackID");
      if (id.empty()) continue;
      XmlTrack track;
      track.path = pathOf(t.attribute("Location"));
      const std::string artist = t.attribute("Artist"), title = t.attribute("Name");
      track.name = artist.empty() ? title : title.empty() ? artist : artist + " - " + title;
      track.bpm = number(t.attribute("AverageBpm"));
      track.seconds = number(t.attribute("TotalTime"));
      out.tracks[id] = std::move(track);
    } else if (t.name == "NODE") {
      if (t.closing) {
        if (nodes.empty()) continue;
        if (nodes.back().playlist && !current.tracks.empty()) out.playlists.push_back(std::move(current));
        nodes.pop_back();
        continue;
      }
      if (t.alone) continue;  // nothing inside
      std::string name = t.attribute("Name");
      const bool playlist = t.attribute("Type") == "1";
      const std::string above = nodes.empty() ? std::string() : nodes.back().prefix;
      if (name.empty()) name = untitled;
      if (playlist) {
        current = {above + name, {}};
        nodes.push_back({above, true});
      } else {
        nodes.push_back({nodes.empty() && name == "ROOT" ? std::string() : above + name + " / ", false});
      }
    }
  }
  return ours;
}

bool readGrid(std::string_view bytes, Grid& out) {
  if (bytes.substr(0, 4) != "PMAI") return false;
  out = {};
  std::vector<uint32_t> tempos;
  for (size_t at = be(bytes, 4, 4); at >= 12 && at + 12 <= bytes.size();) {
    const std::string_view tag = bytes.substr(at, 4);
    const size_t head = be(bytes, at + 4, 4), size = be(bytes, at + 8, 4);
    if (size < 12 || size > bytes.size() - at) break;
    const std::string_view s = bytes.substr(at, size);
    if (tag == "PPTH") {
      if (s.size() > 16) out.file = fromUtf16(s.substr(16, be(s, 12, 4)));
    } else if (tag == "PQTZ" && out.beats.empty() && head >= 24 && head <= size) {
      const size_t n = std::min<size_t>(be(s, 20, 4), (size - head) / 8);
      int anchor = -1;
      double last = -1;
      for (size_t i = 0; i < n; i++) {
        const size_t b = head + i * 8;
        const double time = be(s, b + 4, 4) / 1000.0;
        if (time <= last) continue;  // out of order: damaged
        last = time;
        if (anchor < 0 && be(s, b, 2) == 1) anchor = static_cast<int>(out.beats.size());
        out.beats.push_back(time);
        if (const uint32_t tempo = be(s, b + 2, 2)) tempos.push_back(tempo);
      }
      out.barAnchor = std::max(0, anchor);
    }
    at += size;
  }
  if (out.file.empty() || out.beats.size() < 8 || tempos.empty()) return false;
  const auto middle = tempos.begin() + static_cast<std::ptrdiff_t>(tempos.size() / 2);
  std::nth_element(tempos.begin(), middle, tempos.end());
  out.bpm = *middle / 100.0;
  return out.bpm >= 20 && out.bpm <= 400;
}

}  // namespace omapp::rekordbox
