#include "model/library.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "gfx/picture.h"

namespace omapp {

namespace {

constexpr size_t kMaxHistory = 300;
constexpr double kBeatUnit = 1e5;

double nowMs() { return std::floor(sys::unixTime() * 1000); }

// A line of the journal being written: only what is not the default.
class Line {
 public:
  explicit Line(std::string_view key) { str("k", key); }
  void str(const char* name, std::string_view v) {
    field(name);
    om::json::appendQuoted(text_, v);
  }
  void text(const char* name, const std::string& v) {
    if (!v.empty()) str(name, v);
  }
  void num(const char* name, double v) {
    field(name);
    om::json::appendNumber(text_, v);
  }
  void nonZero(const char* name, double v) {
    if (v != 0 && om::isSet(v)) num(name, v);
  }
  void raw(const char* name, std::string_view v) {
    field(name);
    text_ += v;
  }
  std::string done() { return text_ + "}\n"; }
  std::string object() { return text_ + "}"; }

 private:
  void field(const char* name) {
    text_ += text_.empty() ? "{\"" : ",\"";
    text_ += name;
    text_ += "\":";
  }
  std::string text_;
};

enum Flags : int { kManual = 1, kManualBpm = 2, kManualOffset = 4, kRekordbox = 8, kAligned = 16, kKeyFailed = 32, kQuickPreview = 64 };

std::string lineOf(const std::string& key, const Known& k) {
  Line l(key);
  l.nonZero("v", k.version);
  l.nonZero("bpm", k.bpm);
  if (om::isSet(k.beatOffset)) l.num("off", k.beatOffset);
  if (!k.beats.empty()) l.str("beats", base64(k.beats));
  if (k.barAnchorAuto) l.num("auto", *k.barAnchorAuto);
  if (k.barAnchor) l.num("bar", *k.barAnchor);
  if (k.gridShift) l.num("shift", *k.gridShift);
  const int flags = (k.manual ? kManual : 0) | (k.manualBpm ? kManualBpm : 0) | (k.manualOffset ? kManualOffset : 0) | (k.rekordbox ? kRekordbox : 0) |
                    (k.aligned ? kAligned : 0) | (k.keyFailed ? kKeyFailed : 0) | (k.quickPreview ? kQuickPreview : 0);
  l.nonZero("flags", flags);
  l.nonZero("dur", k.duration);
  if (k.musicKey >= 0) l.num("key", k.musicKey);
  if (k.hasCues()) {
    std::string cues = "[";
    for (double c : k.hotCues) {
      if (cues.size() > 1) cues += ',';
      om::json::appendNumber(cues, c);
    }
    l.raw("cues", cues + "]");
  }
  if (!k.preview.empty()) l.str("pv", base64(k.preview));
  l.nonZero("seen", k.seen);
  return l.done();
}

Known knownOf(const Json& j) {
  Known k;
  k.version = static_cast<int>(j["v"].asNumber(0));
  k.bpm = j["bpm"].asNumber(0);
  k.beatOffset = j["off"].asNumber(om::kNaN);
  k.beats = unbase64(j["beats"].asString());
  if (j["auto"].isNumber()) k.barAnchorAuto = static_cast<int>(j["auto"].asNumber(0));
  if (j["bar"].isNumber()) k.barAnchor = static_cast<int>(j["bar"].asNumber(0));
  if (j["shift"].isNumber()) k.gridShift = j["shift"].asNumber(0);
  const int flags = static_cast<int>(j["flags"].asNumber(0));
  k.manual = (flags & kManual) != 0;
  k.manualBpm = (flags & kManualBpm) != 0;
  k.manualOffset = (flags & kManualOffset) != 0;
  k.rekordbox = (flags & kRekordbox) != 0;
  k.aligned = (flags & kAligned) != 0;
  k.keyFailed = (flags & kKeyFailed) != 0;
  k.quickPreview = (flags & kQuickPreview) != 0;
  k.duration = j["dur"].asNumber(0);
  k.musicKey = static_cast<int>(j["key"].asNumber(kNoKey));
  for (size_t i = 0; i < k.hotCues.size(); i++) k.hotCues[i] = j["cues"].at(i).asNumber(om::kNaN);
  k.preview = unbase64(j["pv"].asString());
  k.seen = j["seen"].asNumber(0);
  return k;
}

std::string refOf(const Track& t) {
  Line l(t.key);
  l.str("name", t.name);
  l.text("path", t.path);
  if (t.kind == Track::Kind::SoundCloud) l.num("sc", 1);
  l.text("scId", t.scId);
  l.text("acct", t.account);
  l.text("art", t.artwork);
  l.text("wave", t.waveform);
  l.text("url", t.url);
  if (t.snippet) l.num("snip", 1);
  l.nonZero("bpm", t.bpm);
  l.nonZero("dur", t.duration);
  if (t.musicKey >= 0) l.num("mk", t.musicKey);
  l.nonZero("added", t.addedAt);
  l.nonZero("at", t.playedAt);
  return l.object();
}

TrackPtr trackOfRef(const Json& j) {
  Track t;
  t.key = j["k"].asString();
  t.name = j["name"].asString();
  t.path = j["path"].asString();
  t.kind = j.has("sc") ? Track::Kind::SoundCloud : Track::Kind::File;
  t.scId = j["scId"].asString();
  t.account = j["acct"].asString();
  t.artwork = j["art"].asString();
  t.waveform = j["wave"].asString();
  t.url = j["url"].asString();
  t.snippet = j.has("snip");
  t.bpm = j["bpm"].asNumber(0);
  t.duration = j["dur"].asNumber(0);
  t.musicKey = static_cast<int>(j["mk"].asNumber(kNoKey));
  t.addedAt = j["added"].asNumber(0);
  t.playedAt = j["at"].asNumber(0);
  return t.key.empty() ? nullptr : finish(std::move(t));
}

std::string refsOf(const std::vector<TrackPtr>& tracks) {
  std::string s = "[";
  for (const TrackPtr& t : tracks) {
    if (s.size() > 1) s += ',';
    s += refOf(*t);
  }
  return s + "]";
}

std::vector<TrackPtr> tracksOfRefs(const Json& list) {
  std::vector<TrackPtr> out;
  out.reserve(list.size());
  for (const Json& j : list.items()) {
    if (TrackPtr t = trackOfRef(j)) out.push_back(std::move(t));
  }
  return out;
}

std::string lineOf(const Playlist& p) {
  Line l("pl:" + p.id);
  l.str("name", p.name);
  l.str("sort", sortName(p.sort.by));
  if (p.sort.descending) l.num("desc", 1);
  l.raw("tracks", refsOf(p.tracks));
  return l.done();
}

std::string historyLine(const std::vector<TrackPtr>& history) {
  Line l("__history");
  l.raw("list", refsOf(history));
  return l.done();
}

std::string orderLine(const std::vector<std::shared_ptr<Playlist>>& playlists) {
  std::string ids = "[";
  for (const auto& p : playlists) {
    if (ids.size() > 1) ids += ',';
    om::json::appendQuoted(ids, p->id);
  }
  Line l("__playlists");
  l.raw("order", ids + "]");
  return l.done();
}

// ---- the file of the Electron version --------------------------------------------

// A little waveform kept as a picture of 150 x 26 pixels over nothing.
std::string previewOfPicture(const std::string& dataUrl) {
  const size_t comma = dataUrl.find(',');
  if (comma == std::string::npos || dataUrl.compare(0, 5, "data:") != 0) return {};
  const std::string png = unbase64(std::string_view(dataUrl).substr(comma + 1));
  int w = 0, h = 0;
  std::vector<uint8_t> rgba;
  if (!decodePixels(reinterpret_cast<const uint8_t*>(png.data()), png.size(), &w, &h, rgba) || w > 256) return {};
  const float middle = static_cast<float>(h) / 2, unit = middle * 0.96f;
  std::string out;
  out.reserve(static_cast<size_t>(w) * 5);
  for (int x = 0; x < w; x++) {
    int first = -1, last = -1;
    for (int y = 0; y < h; y++) {
      if (rgba[static_cast<size_t>((y * w + x) * 4 + 3)] < 64) continue;
      if (first < 0) first = y;
      last = y;
    }
    const auto byte = [](float v) { return static_cast<char>(static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255 + 0.5f)); };
    out += byte(first < 0 ? 0 : (middle - static_cast<float>(first)) / unit);
    out += byte(first < 0 ? 0 : (static_cast<float>(last) + 1 - middle) / unit);
    const uint8_t* c = &rgba[static_cast<size_t>((std::max(0, (first + last) / 2) * w + x) * 4)];
    for (int i = 0; i < 3; i++) out += static_cast<char>(first < 0 ? 0 : c[i]);
  }
  return out;
}

Known knownOfElectron(const Json& j) {
  Known k;
  k.version = static_cast<int>(j["v"].asNumber(0));
  k.bpm = j["bpm"].asNumber(0);
  k.beatOffset = j["beatOffset"].asNumber(om::kNaN);
  std::vector<double> beats;
  for (const Json& b : j["beats"].items()) beats.push_back(b.asNumber(0));
  k.beats = packBeats(beats);
  if (j["barAnchorAuto"].isNumber()) k.barAnchorAuto = static_cast<int>(j["barAnchorAuto"].asNumber(0));
  if (j["barAnchor"].isNumber()) k.barAnchor = static_cast<int>(j["barAnchor"].asNumber(0));
  if (j["gridShift"].isNumber()) k.gridShift = j["gridShift"].asNumber(0);
  k.manual = j["manual"].asBool();
  k.manualBpm = j["manualBpm"].asBool();
  k.manualOffset = j["manualOffset"].asBool();
  k.rekordbox = j["rb"].asBool();
  k.aligned = j["rbAligned"].asBool();
  k.duration = j["duration"].asNumber(0);
  k.musicKey = static_cast<int>(j["musicKey"].asNumber(kNoKey));
  k.keyFailed = j["keyFail"].asBool();
  for (size_t i = 0; i < k.hotCues.size(); i++) k.hotCues[i] = j["hotCues"].at(i).asNumber(om::kNaN);
  k.preview = previewOfPicture(j["preview"].asString());
  k.quickPreview = !k.preview.empty() && j["previewQ"].asBool();
  k.seen = j["seen"].asNumber(0);
  return k;
}

TrackPtr trackOfElectron(const Json& j) {
  Track t;
  t.key = j["key"].asString();
  t.name = j["name"].asString();
  t.path = j["path"].asString();
  const Json& id = j["scId"];
  t.scId = id.isString() ? id.asString() : (id.isNumber() ? om::json::stringify(id) : "");
  t.kind = j["sc"].asBool() ? Track::Kind::SoundCloud : Track::Kind::File;
  if (j["acctId"].isString()) t.account = j["acctId"].asString();
  if (j["artwork"].isString()) t.artwork = j["artwork"].asString();
  t.bpm = j["bpm"].asNumber(0);
  t.duration = j["duration"].asNumber(0);
  t.musicKey = static_cast<int>(j["musicKey"].asNumber(kNoKey));
  t.addedAt = j["addedAt"].asNumber(0);
  t.playedAt = j["at"].asNumber(0);
  return t.key.empty() ? nullptr : finish(std::move(t));
}

struct ElectronData {
  std::vector<std::pair<std::string, Known>> known;
  std::vector<std::shared_ptr<Playlist>> playlists;
  std::vector<TrackPtr> history;
  std::string folder;
  bool ok = false;
};

ElectronData readElectron(const std::string& file) {
  ElectronData d;
  std::string text;
  if (!sys::readFile(file, text, size_t{1} << 30)) return d;
  d.ok = eachMember(text, [&](const std::string& key, std::string_view value) {
    Json j;
    std::string err;
    if (!om::json::parse(value, j, &err)) return;
    if (key == "__folder") {
      d.folder = j.asString();
    } else if (key == "__history") {
      for (const Json& t : j.items()) {
        if (TrackPtr p = trackOfElectron(t)) d.history.push_back(std::move(p));
      }
    } else if (key == "__playlists") {
      for (const Json& p : j.items()) {
        auto list = std::make_shared<Playlist>();
        list->id = p["id"].isString() ? p["id"].asString() : om::json::stringify(p["id"]);
        list->name = p["name"].asString();
        if (p["sort"].isObject()) list->sort = {sortColumn(p["sort"]["col"].asString()), p["sort"]["dir"].asNumber(1) < 0};
        for (const Json& t : p["tracks"].items()) {
          if (TrackPtr q = trackOfElectron(t)) list->tracks.push_back(std::move(q));
        }
        if (!list->id.empty()) d.playlists.push_back(std::move(list));
      }
    } else if (key.compare(0, 2, "__") != 0 && j.isObject()) {
      d.known.emplace_back(key, knownOfElectron(j));
    }
  });
  return d;
}

void putVarint(std::string& out, int64_t v) {
  uint64_t z = (static_cast<uint64_t>(v) << 1) ^ static_cast<uint64_t>(v >> 63);
  while (z >= 128) {
    out += static_cast<char>(z | 128);
    z >>= 7;
  }
  out += static_cast<char>(z);
}

}  // namespace

Json trackJson(const Track& t) {
  Json j;
  std::string err;
  if (!om::json::parse(refOf(t), j, &err)) j = Json::object();
  return j;
}

TrackPtr trackOfJson(const Json& j) { return trackOfRef(j); }

// ---------------------------------------------------------------------------
// Small things
// ---------------------------------------------------------------------------

std::string packBeats(const std::vector<double>& seconds) {
  std::string out;
  int64_t last = 0, step = 0;
  for (double s : seconds) {
    const int64_t v = std::llround(s * kBeatUnit);
    putVarint(out, v - last - step);
    step = v - last;
    last = v;
  }
  return out;
}

std::vector<double> unpackBeats(std::string_view packed) {
  std::vector<double> out;
  out.reserve(packed.size());
  int64_t last = 0, step = 0;
  for (size_t i = 0; i < packed.size();) {
    uint64_t z = 0;
    int shift = 0;
    bool more = true;
    while (more && i < packed.size() && shift < 63) {
      const auto b = static_cast<uint8_t>(packed[i++]);
      z |= static_cast<uint64_t>(b & 127) << shift;
      shift += 7;
      more = (b & 128) != 0;
    }
    if (more) break;
    step += static_cast<int64_t>(z >> 1) ^ -static_cast<int64_t>(z & 1);
    last += step;
    out.push_back(static_cast<double>(last) / kBeatUnit);
  }
  return out;
}

std::string base64(std::string_view in) {
  static const char kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve((in.size() + 2) / 3 * 4);
  for (size_t i = 0; i < in.size(); i += 3) {
    const size_t n = std::min<size_t>(3, in.size() - i);
    uint32_t v = 0;
    for (size_t k = 0; k < 3; k++) v = (v << 8) | (k < n ? static_cast<uint8_t>(in[i + k]) : 0u);
    for (size_t k = 0; k < 4; k++) out += k <= n ? kDigits[(v >> (18 - 6 * k)) & 63] : '=';
  }
  return out;
}

std::string unbase64(std::string_view in) {
  static const auto kValues = [] {
    std::array<int8_t, 256> t;
    t.fill(-1);
    for (int i = 0; i < 26; i++) t[static_cast<size_t>('A' + i)] = static_cast<int8_t>(i), t[static_cast<size_t>('a' + i)] = static_cast<int8_t>(26 + i);
    for (int i = 0; i < 10; i++) t[static_cast<size_t>('0' + i)] = static_cast<int8_t>(52 + i);
    t['+'] = t['-'] = 62;
    t['/'] = t['_'] = 63;
    return t;
  }();
  std::string out;
  out.reserve(in.size() / 4 * 3);
  uint32_t v = 0;
  int bits = 0;
  for (char c : in) {
    const int d = kValues[static_cast<uint8_t>(c)];
    if (d < 0) continue;
    v = (v << 6) | static_cast<uint32_t>(d);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out += static_cast<char>((v >> bits) & 255);
    }
  }
  return out;
}

bool eachMember(std::string_view s, const std::function<void(const std::string& key, std::string_view value)>& member) {
  size_t i = s.substr(0, 3) == "\xEF\xBB\xBF" ? 3 : 0;
  const auto blank = [&] {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) i++;
  };
  const auto quoted = [&] {  // from its first quote to after the last
    i++;
    while (i < s.size() && s[i] != '"') i += s[i] == '\\' ? 2 : 1;
    i++;
    return i <= s.size();
  };
  blank();
  if (i >= s.size() || s[i] != '{') return false;
  i++;
  for (;;) {
    blank();
    if (i < s.size() && s[i] == ',') {
      i++;
      continue;
    }
    if (i < s.size() && s[i] == '}') return true;
    if (i >= s.size() || s[i] != '"') return false;
    size_t from = i;
    if (!quoted()) return false;
    Json name;
    std::string err;
    if (!om::json::parse(s.substr(from, i - from), name, &err)) return false;
    blank();
    if (i >= s.size() || s[i] != ':') return false;
    i++;
    blank();
    from = i;
    int depth = 0;
    while (i < s.size()) {
      const char c = s[i];
      if (c == '"') {
        if (!quoted()) return false;
        if (depth == 0) break;
        continue;
      }
      if (depth == 0 && (c == ',' || c == '}')) break;
      i++;
      if (c == '{' || c == '[') depth++;
      if ((c == '}' || c == ']') && --depth == 0) break;
    }
    if (depth != 0 || i >= s.size()) return false;
    member(name.asString(), s.substr(from, i - from));
  }
}

bool Known::hasCues() const {
  return std::any_of(hotCues.begin(), hotCues.end(), [](double c) { return om::isSet(c); });
}

om::BeatGrid gridOf(const Known& k) {
  om::BeatGrid g;
  if (!k.hasTempo()) return g;
  g.bpm = k.bpm;
  g.beatOffset = k.beatOffset;
  g.beats = unpackBeats(k.beats);
  g.gridShift = k.gridShift.value_or(0);
  g.barAnchor = k.barAnchor.value_or(k.barAnchorAuto.value_or(0));
  return g;
}

Known merged(const Known& base, const Known& over) {
  Known k = over;
  if ((base.keepsGrid() && !over.handGrid()) || (base.hasTempo() && !over.hasTempo())) {
    k.version = base.version;
    k.bpm = base.bpm;
    k.beatOffset = base.beatOffset;
    k.beats = base.beats;
    k.barAnchorAuto = base.barAnchorAuto;
    k.barAnchor = base.barAnchor;
    k.gridShift = base.gridShift;
    k.manual = base.manual;
    k.manualBpm = base.manualBpm;
    k.manualOffset = base.manualOffset;
    k.rekordbox = base.rekordbox;
    k.aligned = base.aligned;
  }
  if (!over.hasCues()) k.hotCues = base.hotCues;
  if (over.duration <= 0) k.duration = base.duration;
  if (over.musicKey < 0) k.musicKey = base.musicKey, k.keyFailed = base.keyFailed;
  if (over.preview.empty() || (over.quickPreview && !base.preview.empty() && !base.quickPreview)) k.preview = base.preview, k.quickPreview = base.quickPreview;
  k.seen = std::max(base.seen, over.seen);
  return k;
}

bool isAudio(const std::string& path) {
  static const std::unordered_set<std::string> kTypes{"mp3", "wav", "flac", "aif", "aiff", "aifc", "ogg", "m4a", "aac", "opus", "webm"};
  return kTypes.count(sys::extension(path)) != 0;
}

TrackPtr finish(Track t) {
  const size_t dash = t.name.find(" - ");
  if (dash != std::string::npos && dash > 0) {
    t.artist = t.name.substr(0, dash);
    t.title = t.name.substr(dash + 3);
  } else {
    t.artist.clear();
    t.title = t.name;
  }
  t.lower = sys::lower(t.name);
  t.order = sys::sortKey(t.name);
  return std::make_shared<Track>(std::move(t));
}

TrackPtr trackOf(const sys::Entry& file) {
  Track t;
  t.name = sys::withoutExtension(file.name);
  t.path = file.path;
  t.size = file.size;
  t.modified = file.modified;
  t.key = file.path + "|" + std::to_string(file.size) + "|" + std::to_string(std::llround(file.modified * 1000));
  return finish(std::move(t));
}

namespace {
constexpr std::pair<Column, const char*> kColumns[] = {{Column::Title, "title"}, {Column::Artist, "artist"}, {Column::Bpm, "bpm"},
                                                       {Column::Key, "key"},     {Column::Duration, "dur"},  {Column::Added, "addedAt"}};
}
std::string sortName(Column c) {
  for (const auto& [column, name] : kColumns) {
    if (column == c) return name;
  }
  return {};
}
Column sortColumn(std::string_view s) {
  for (const auto& [column, name] : kColumns) {
    if (s == name) return column;
  }
  return Column::None;
}

Analysis parseAnalysis(const Json& j) {
  Analysis a;
  a.duration = j["duration"].asNumber(0);
  const Json& tempo = j["tempo"];
  a.bpm = tempo["bpm"].asNumber(0);
  a.beatOffset = tempo["beatOffset"].asNumber(om::kNaN);
  for (const Json& b : tempo["beats"].items()) a.beats.push_back(b.asNumber(0));
  a.barAnchor = static_cast<int>(tempo["barAnchor"].asNumber(0));
  a.musicKey = static_cast<int>(j["key"]["code"].asNumber(kNoKey));
  const Json &top = j["preview"]["top"], &bottom = j["preview"]["bottom"], &color = j["preview"]["color"];
  const auto byte = [](double v) { return static_cast<char>(static_cast<uint8_t>(std::clamp(std::fabs(v), 0.0, 1.0) * 255 + 0.5)); };
  for (size_t i = 0; i < std::min(top.size(), color.size()); i++) {
    a.preview += byte(top.at(i).asNumber(0));
    a.preview += byte(bottom.at(i).asNumber(0));
    const auto c = static_cast<uint32_t>(color.at(i).asNumber(0));
    for (int s : {16, 8, 0}) a.preview += static_cast<char>((c >> s) & 255);
  }
  return a;
}

// ---------------------------------------------------------------------------
// Journal
// ---------------------------------------------------------------------------

bool Library::readLine(std::string_view line) {
  Json j;
  std::string err;
  if (!om::json::parse(line, j, &err) || !j.isObject()) return false;
  const std::string& key = j["k"].asString();
  if (key.empty()) return false;
  if (key == "__history") {
    history = tracksOfRefs(j["list"]);
  } else if (key == "__played") {
    if (TrackPtr t = trackOfRef(j["t"])) {
      std::erase_if(history, [&](const TrackPtr& h) { return h->key == t->key; });
      history.insert(history.begin(), std::move(t));
      if (history.size() > kMaxHistory) history.resize(kMaxHistory);
    }
  } else if (key == "__playlists") {
    std::vector<std::shared_ptr<Playlist>> ordered;
    for (const Json& id : j["order"].items()) {
      if (auto p = playlist(id.asString())) ordered.push_back(std::move(p));
    }
    for (const auto& p : playlists) {
      if (std::find(ordered.begin(), ordered.end(), p) == ordered.end()) ordered.push_back(p);
    }
    playlists = std::move(ordered);
  } else if (key.compare(0, 3, "pl:") == 0) {
    const std::string id = key.substr(3);
    if (j.has("del")) {
      std::erase_if(playlists, [&](const auto& p) { return p->id == id; });
      return true;
    }
    auto p = playlist(id);
    if (!p) playlists.push_back(p = std::make_shared<Playlist>());
    *p = {id, j["name"].asString(), tracksOfRefs(j["tracks"]), {sortColumn(j["sort"].asString()), j.has("desc")}};
  } else if (key.compare(0, 2, "__") != 0) {
    if (j.has("del")) known_.erase(key);
    else known_[key] = std::make_shared<const Known>(knownOf(j));
  }
  return true;
}

Library::Lines Library::read(const std::string& text) {
  Lines n;
  for (size_t from = 0; from < text.size();) {
    size_t end = text.find('\n', from);
    const bool cut = end == std::string::npos;  // the application died while writing it
    if (cut) end = text.size();
    if (end > from) {
      if (readLine(std::string_view(text).substr(from, end - from))) n.good++;
      else if (!cut) n.bad++;
    }
    lines_++;
    from = end + 1;
  }
  return n;
}

void Library::open(const std::string& folder) {
  path_ = sys::join(folder, "library.jsonl");
  const std::string backup = path_ + ".bak";
  auto text = std::make_shared<std::string>();
  constexpr size_t kLimit = size_t{2} << 30;
  const bool there = sys::exists(path_);
  if (there && !sys::readFile(path_, *text, kLimit)) {
    logLine("library: cannot be read, nothing will be written");
    readOnly_ = true;
    return;
  }
  const Lines found = read(*text);
  if (found.good > 0 && found.bad == 0) {
    // What it was when the application started, once per launch.
    saver_.write(backup, [text] { return *text; });
    const size_t useful = known_.size() + playlists.size() + 2;
    if (lines_ > useful + useful / 3 + 200 || text->back() != '\n') rewrite(false);
    return;
  }

  // Damaged, emptied or gone: what the backup knows, then the lines that can still be read.
  std::string saved;
  sys::Entry file;
  const bool locked = sys::info(backup, file) && !sys::readFile(backup, saved, kLimit);
  known_.clear();
  playlists.clear();
  history.clear();
  lines_ = 0;
  const Lines old = read(saved);
  read(*text);
  if (text->empty() && saved.empty() && !locked) return;  // the first launch
  if (!text->empty()) {
    issue_.aside = format("library.jsonl.damaged-%.0f", nowMs());
    if (!sys::copyFile(path_, sys::join(folder, issue_.aside))) readOnly_ = true;
  }
  if (locked && !found.good) readOnly_ = true;
  logLine(format("library: damaged or gone (%zu lines read, %zu lost), %zu lines of the backup%s", found.good, found.bad, old.good, readOnly_ ? ", nothing will be written" : ""));
  if (readOnly_) return;
  issue_.kind = found.good ? Issue::Repaired : old.good ? Issue::Restored : Issue::Lost;
  issue_.date = file.modified;
  rewrite(!locked);
}

void Library::rewrite(bool backupToo) {
  if (readOnly_) return;
  // Everything here is immutable but the playlists: their lines are made now.
  std::string rest = historyLine(history);
  for (const auto& p : playlists) rest += lineOf(*p);
  rest += orderLine(playlists);
  const auto make = [known = std::make_shared<const Map>(known_), rest = std::move(rest)] {
    std::string text = rest;
    for (const auto& [key, k] : *known) text += lineOf(key, *k);
    return text;
  };
  saver_.write(path_, make);
  if (backupToo) saver_.write(path_ + ".bak", make);
  lines_ = known_.size() + playlists.size() + 2;
}

void Library::put(const std::string& line) {
  revision_++;
  if (readOnly_ || path_.empty()) return;
  saver_.append(path_, line);
  lines_++;
}

// ---------------------------------------------------------------------------
// Facts
// ---------------------------------------------------------------------------

KnownPtr Library::known(const std::string& key) const {
  const auto it = known_.find(key);
  return it == known_.end() ? nullptr : it->second;
}

void Library::edit(const std::string& key, const std::function<void(Known&)>& change) {
  if (key.empty()) return;
  KnownPtr& slot = known_[key];
  Known k = slot ? *slot : Known{};
  change(k);
  slot = std::make_shared<const Known>(std::move(k));
  put(lineOf(key, *slot));
}

void Library::forget(const std::string& key) {
  if (known_.erase(key) == 0) return;
  Line l(key);
  l.num("del", 1);
  put(l.done());
}

void Library::store(const std::string& key, const Analysis& a, bool snippet) {
  edit(key, [&](Known& k) {
    if (a.duration > 0 && !snippet) k.duration = a.duration;
    if (a.tempo && !snippet) {
      if (!k.keepsGrid()) {
        k.bpm = a.bpm;
        k.beatOffset = a.beatOffset;
        k.beats = packBeats(a.beats);
        k.barAnchorAuto = a.barAnchor;
      }
      k.version = kAnalysisVersion;
    }
    if (a.key) {
      k.musicKey = a.musicKey;
      k.keyFailed = a.musicKey < 0;
    }
    if (!a.preview.empty()) {
      k.preview = a.preview;
      k.quickPreview = false;
    }
  });
}

void Library::relocate(const Moves& files) {
  std::unordered_map<std::string_view, const Track*> now;
  for (const auto& [from, to] : files) {
    if (from->key == to->key) continue;
    now[from->key] = to.get();
    if (const KnownPtr old = known(from->key)) {
      edit(to->key, [&](Known& k) { k = merged(k, *old); });
      forget(from->key);
    }
  }
  const auto follow = [&](std::vector<TrackPtr>& list) {
    bool changed = false;
    for (TrackPtr& t : list) {
      const auto found = now.find(t->key);
      if (found == now.end()) continue;
      Track moved = *found->second;
      moved.addedAt = t->addedAt;
      moved.playedAt = t->playedAt;
      t = std::make_shared<Track>(std::move(moved));
      changed = true;
    }
    return changed;
  };
  for (const auto& p : playlists) {
    if (follow(p->tracks)) save(*p);
  }
  if (follow(history)) put(historyLine(history));
}

void Library::pruneMissing(std::function<void(const Pruned&)> done) {
  const auto fileOf = [](const std::string& key) { return key.rfind("sc:", 0) == 0 ? std::string() : key.substr(0, key.find('|')); };
  std::vector<std::string> files;
  for (const auto& [key, k] : known_) {
    if (std::string file = fileOf(key); !file.empty()) files.push_back(std::move(file));
  }
  using Gone = std::unordered_map<std::string, bool>;  // false = its folder is not there either
  workers_.run(
      [files = std::move(files)] {
        Gone gone, folders;
        for (const std::string& file : files) {
          if (gone.count(file) != 0 || sys::exists(file)) continue;
          const std::string folder = sys::folderOf(file);
          const auto [at, unseen] = folders.try_emplace(folder, false);
          if (unseen) at->second = !folder.empty() && sys::exists(folder);
          gone[file] = at->second;
        }
        return gone;
      },
      [this, fileOf, done = std::move(done)](const Gone& gone) {
        Pruned p;
        std::vector<std::string> away;
        for (const auto& [key, k] : known_) {
          const auto at = gone.find(fileOf(key));
          if (at == gone.end()) continue;
          if (!at->second) p.unknown++;
          else if (k->hasCues() || k->handGrid()) p.kept++;
          else away.push_back(key);
        }
        for (const std::string& key : away) forget(key);
        p.removed = static_cast<int>(away.size());
        if (done) done(p);
      });
}

double Library::bpmOf(const Track& t) const {
  const KnownPtr k = known(t.key);
  return k && k->hasTempo() ? k->bpm : t.bpm;
}

double Library::durationOf(const Track& t) const {
  const KnownPtr k = known(t.key);
  return k && k->duration > 0 ? k->duration : t.duration;
}

int Library::keyOf(const Track& t) const {
  const KnownPtr k = known(t.key);
  return k && k->musicKey >= 0 ? k->musicKey : t.musicKey;
}

// ---------------------------------------------------------------------------
// Playlists and history
// ---------------------------------------------------------------------------

std::shared_ptr<Playlist> Library::playlist(const std::string& id) const {
  for (const auto& p : playlists) {
    if (p->id == id) return p;
  }
  return nullptr;
}

std::shared_ptr<Playlist> Library::addPlaylist(const std::string& name) {
  auto p = std::make_shared<Playlist>();
  double id = nowMs();
  while (playlist(format("%.0f", id))) id++;
  p->id = format("%.0f", id);
  p->name = name;
  playlists.push_back(p);
  save(*p);
  return p;
}

void Library::removePlaylist(const std::string& id) {
  if (std::erase_if(playlists, [&](const auto& p) { return p->id == id; }) == 0) return;
  Line l("pl:" + id);
  l.num("del", 1);
  put(l.done());
}

void Library::save(const Playlist& p) { put(lineOf(p)); }

bool Library::add(Playlist& p, const Track& t) {
  if (!t.playable() || std::any_of(p.tracks.begin(), p.tracks.end(), [&](const TrackPtr& x) { return x->key == t.key; })) return false;
  Track ref = t;
  ref.addedAt = nowMs();
  ref.playedAt = 0;
  p.tracks.push_back(std::make_shared<Track>(std::move(ref)));
  save(p);
  return true;
}

void Library::played(const Track& t) {
  Track ref = t;
  ref.playedAt = nowMs();
  ref.addedAt = 0;
  std::erase_if(history, [&](const TrackPtr& h) { return h->key == t.key; });
  history.insert(history.begin(), std::make_shared<Track>(std::move(ref)));
  if (history.size() > kMaxHistory) history.resize(kMaxHistory);
  Line l("__played");
  l.raw("t", refOf(*history.front()));
  put(l.done());
}

void Library::removeFromHistory(const std::string& key) {
  if (std::erase_if(history, [&](const TrackPtr& h) { return h->key == key; }) != 0) put(historyLine(history));
}

void Library::clearHistory() {
  history.clear();
  revision_++;
  rewrite(true);  // what was played must not stay in the files
}

void Library::sort(std::vector<TrackPtr>& rows, Sort s) const {
  if (s.by == Column::None) return;
  const auto first = std::find_if(rows.begin(), rows.end(), [](const TrackPtr& t) { return t->playable(); });
  struct Item {
    TrackPtr track;
    std::string text;
    double value = 0;
    bool unknown = false;
  };
  const bool texts = s.by == Column::Title || s.by == Column::Artist;
  std::vector<Item> items;
  items.reserve(static_cast<size_t>(rows.end() - first));
  for (auto it = first; it != rows.end(); ++it) {
    Item x{*it, {}, 0, false};
    const Track& t = **it;
    switch (s.by) {
      case Column::Title: x.text = sys::sortKey(t.title); break;
      case Column::Artist: x.text = sys::sortKey(t.artist); x.unknown = t.artist.empty(); break;
      case Column::Bpm: x.value = bpmOf(t); x.unknown = x.value <= 0; break;
      case Column::Duration: x.value = durationOf(t); x.unknown = x.value <= 0; break;
      case Column::Key: {
        const int key = keyOf(t);
        const std::string label = camelotLabel(key);
        x.unknown = label.size() < 2;
        if (!x.unknown) x.value = std::atoi(label.c_str()) * 2 + (label.back() == 'B' ? 1 : 0);
        break;
      }
      case Column::Added: x.value = t.addedAt; break;
      case Column::None: break;
    }
    items.push_back(std::move(x));
  }
  std::stable_sort(items.begin(), items.end(), [&](const Item& a, const Item& b) {
    if (a.unknown != b.unknown) return b.unknown;
    if (a.unknown) return false;
    if (texts) return s.descending ? b.text < a.text : a.text < b.text;
    return s.descending ? b.value < a.value : a.value < b.value;
  });
  std::transform(items.begin(), items.end(), first, [](Item& x) { return std::move(x.track); });
}

void Library::importElectron(const std::string& cacheFile, std::function<void(int tracks, const std::string& musicFolder)> done) {
  workers_.run([cacheFile] { return readElectron(cacheFile); },
               [this, done = std::move(done)](ElectronData d) {
                 for (auto& [key, k] : d.known) {
                   KnownPtr& slot = known_[key];
                   slot = std::make_shared<const Known>(slot ? merged(k, *slot) : std::move(k));
                 }
                 for (auto& p : d.playlists) {
                   if (!playlist(p->id)) playlists.push_back(std::move(p));
                 }
                 for (TrackPtr& t : d.history) {
                   if (history.size() < kMaxHistory && std::none_of(history.begin(), history.end(), [&](const TrackPtr& h) { return h->key == t->key; })) history.push_back(std::move(t));
                 }
                 revision_++;
                 if (d.ok || !d.known.empty()) rewrite(false);
                 if (done) done(static_cast<int>(d.known.size()), d.folder);
               });
}

}  // namespace omapp
