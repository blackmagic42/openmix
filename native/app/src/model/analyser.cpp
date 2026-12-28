#include "model/analyser.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <thread>

#include "om/file_analysis.h"
#include "om/shadow.h"
#include "plugins/plugins.h"

namespace omapp {

namespace {

constexpr int kColumns = 150;
constexpr double kMaxSeconds = 1800;  // a longer file waits for a load on a deck
constexpr double kTimeout = 120;

std::string failure(std::string_view error, std::string_view message) {
  std::string s = "{\"ok\":false,\"error\":";
  om::json::appendQuoted(s, error);
  s += ",\"message\":";
  om::json::appendQuoted(s, message);
  return s + "}";
}

// Decodes with the codecs of the system into a 32-bit float WAV file.
bool toWav(const std::string& from, const std::string& to, std::string* error) {
  om::DecodeError code = om::DecodeError::None;
  std::string message;
  const auto reader = om::openSystemReader(from, &code, &message);
  if (!reader) {
    *error = om::decodeErrorName(code);
    return false;
  }
  std::FILE* const f = sys::createFile(to);
  if (!f) {
    *error = "io";
    return false;
  }
  uint8_t header[44] = {};
  std::fwrite(header, 1, sizeof header, f);
  std::vector<float> block(size_t{65536} * 2);
  uint64_t bytes = 0;
  bool ok = true;
  constexpr uint64_t kLimit = 0xfffff000u;  // of a WAV file
  for (int64_t n; ok && bytes < kLimit - block.size() * sizeof(float) && (n = reader->read(block.data(), 65536)) > 0;) {
    const size_t samples = static_cast<size_t>(n) * 2;
    ok = std::fwrite(block.data(), sizeof(float), samples, f) == samples;
    bytes += samples * sizeof(float);
  }
  const auto rate = static_cast<uint32_t>(reader->sampleRate());
  const auto size = static_cast<uint32_t>(bytes);
  const auto put32 = [&](size_t at, uint32_t v) { std::memcpy(header + at, &v, 4); };
  const auto put16 = [&](size_t at, uint16_t v) { std::memcpy(header + at, &v, 2); };
  std::memcpy(header, "RIFF", 4);
  put32(4, size + 36);
  std::memcpy(header + 8, "WAVEfmt ", 8);
  put32(16, 16);
  put16(20, 3);  // float
  put16(22, 2);
  put32(24, rate);
  put32(28, rate * 8);
  put16(32, 8);
  put16(34, 32);
  std::memcpy(header + 36, "data", 4);
  put32(40, size);
  ok = std::fseek(f, 0, SEEK_SET) == 0 && std::fwrite(header, 1, sizeof header, f) == sizeof header && ok;
  ok = std::fclose(f) == 0 && ok;
  if (ok && bytes > 0) return true;
  *error = ok ? om::decodeErrorName(reader->error() == om::DecodeError::None ? om::DecodeError::Unsupported : reader->error()) : "io";
  sys::removeFile(to);
  return false;
}

}  // namespace

// ---------------------------------------------------------------------------
// Helper
// ---------------------------------------------------------------------------

std::string helperReply(const std::string& text) {
  Json j;
  std::string err;
  if (!om::json::parse(text, j, &err)) return failure("badRequest", err);
  if (j.has("plugins")) return scanReply(j);
  if (j.has("convert")) return toWav(j["convert"].asString(), j["to"].asString(), &err) ? "{\"ok\":true}" : failure(err, "");
  om::FileAnalysisRequest request;
  if (!om::parseFileAnalysis(text, request, &err)) return failure("badRequest", err);
  om::FileAnalysis a = om::analyseFile(request);
  const std::string wav = j["temp"].asString();
  if (a.error == om::DecodeError::Unsupported && !wav.empty()) {
    if (!toWav(request.path, wav, &err)) return failure(err, "");
    request.path = wav;
    a = om::analyseFile(request);
    sys::removeFile(wav);
  }
  return om::fileAnalysisJson(a);
}

int runHelper() {
  for (std::string line; sys::readInput(line);) {
    if (!line.empty() && !sys::writeOutput(helperReply(line) + "\n")) return 1;
  }
  return 0;
}

// ---------------------------------------------------------------------------
// Application
// ---------------------------------------------------------------------------

Analyser::Analyser(Library& library, MainQueue& main, std::string exe, std::string temp)
    : library_(library), main_(main), exe_(std::move(exe)), temp_(std::move(temp)) {
  lanes_.resize(std::clamp<size_t>(std::thread::hardware_concurrency() / 2, 1, 3));
}

void Analyser::stop() {
  *alive_ = false;
  lanes_.clear();
  conversions_.clear();
  tracks_.clear();
}

bool Analyser::wants(const Track& t, bool& tempo, bool& key, bool& preview) const {
  if (t.kind != Track::Kind::File || t.path.empty() || failed_.count(t.key) || tooLong_.count(t.key)) return false;
  const KnownPtr k = library_.known(t.key);
  tempo = !k || k->version < kAnalysisVersion;
  key = !k || (k->musicKey < 0 && !k->keyFailed);
  preview = !k || k->preview.empty() || k->quickPreview;
  return tempo || key || preview;
}

void Analyser::watch(std::vector<TrackPtr> tracks) {
  tracks_ = std::move(tracks);
  rescan();
}

size_t Analyser::skipped() const {
  if (tooLong_.empty()) return 0;
  return static_cast<size_t>(std::count_if(tracks_.begin(), tracks_.end(), [&](const TrackPtr& t) { return tooLong_.count(t->key) != 0; }));
}

void Analyser::rescan() {
  bool a = false, b = false, c = false;
  from_ = 0;
  remaining_ = static_cast<size_t>(std::count_if(tracks_.begin(), tracks_.end(), [&](const TrackPtr& t) { return wants(*t, a, b, c); }));
}

void Analyser::hurry(const TrackPtr& t, bool again) {
  if (again) {
    failed_.erase(t->key);
    tooLong_.erase(t->key);
    forced_.insert(t->key);
  }
  if (std::find(urgent_.begin(), urgent_.end(), t) == urgent_.end()) urgent_.push_back(t);
}

TrackPtr Analyser::next(Lane& lane) {
  bool &tempo = lane.tempo, &key = lane.key, &preview = lane.preview;
  const auto free = [&](const TrackPtr& t) {
    return wants(*t, tempo, key, preview) && std::none_of(lanes_.begin(), lanes_.end(), [&](const Lane& l) { return l.job && l.job->key == t->key; });
  };
  lane.urgent = true;
  while (!urgent_.empty()) {
    const TrackPtr t = std::move(urgent_.front());
    urgent_.erase(urgent_.begin());
    if (free(t)) return t;
  }
  lane.urgent = false;
  for (size_t i = first_; i < std::min(first_ + visible_, tracks_.size()); i++) {
    if (free(tracks_[i])) return tracks_[i];
  }
  bool finished = true;  // everything so far; a track a helper is working on is not
  for (size_t i = from_; i < tracks_.size(); i++) {
    if (free(tracks_[i])) return tracks_[i];
    finished = finished && !wants(*tracks_[i], tempo, key, preview);
    if (finished) from_ = i + 1;
  }
  return nullptr;
}

void Analyser::update(double now, bool playing) {
  now_ = now;
  playing_ = playing;
  if (exe_.empty()) return;
  for (size_t i = 0; i < lanes_.size(); i++) {
    Lane& l = lanes_[i];
    if (l.job) {
      if (now - l.started > kTimeout && l.process) l.process->kill();  // its end is reported like a crash
      continue;
    }
    if ((playing && i > 0) || now < l.restUntil) continue;
    if (remaining_ > 0 || !urgent_.empty()) give(i, now);
    if (!l.job && l.process && now - l.idleSince > 10) l.process.reset();
  }
}

void Analyser::give(size_t index, double now) {
  Lane& l = lanes_[index];
  l.job = next(l);
  if (!l.job) {
    if (std::none_of(lanes_.begin(), lanes_.end(), [](const Lane& x) { return x.job != nullptr; })) remaining_ = 0;
    return;
  }
  l.started = now;
  if (!l.process || !l.process->running()) {
    l.process.reset();
    const int generation = ++l.generation;
    sys::ProcessOptions o;
    o.exe = exe_;
    o.args = {"--analyse"};
    o.line = [this, alive = alive_, index, generation](const std::string& line) {
      main_.post([this, alive, index, generation, line] {
        if (*alive) finished(index, generation, &line);
      });
    };
    o.errorLine = [](const std::string&) {};
    o.exit = [this, alive = alive_, index, generation](int) {
      main_.post([this, alive, index, generation] {
        if (*alive) finished(index, generation, nullptr);
      });
    };
    std::string err;
    l.process = sys::start(o, &err);
    if (!l.process) {
      logLine("analysis: " + err);
      l.job.reset();
      l.restUntil = now + 60;
      return;
    }
  }
  std::string request = "{\"path\":";
  om::json::appendQuoted(request, l.job->path);
  double lo = 85, hi = 170;
  if (const size_t dash = library_.bpmRange.find('-'); dash != std::string::npos) {
    lo = std::atof(library_.bpmRange.c_str());
    hi = std::atof(library_.bpmRange.c_str() + dash + 1);
  }
  request += format(",\"columns\":%d,\"tempo\":%s,\"key\":%s,\"range\":[%g,%g],\"maxSeconds\":%g,\"temp\":", l.preview ? kColumns : 0, l.tempo ? "true" : "false",
                    l.key ? "true" : "false", lo, hi, forced_.count(l.job->key) ? 4 * 3600.0 : kMaxSeconds);
  om::json::appendQuoted(request, sys::join(temp_, format("analysis-%zu.wav", index)));
  if (!l.process->write(request + "}\n")) l.process->kill();
}

void Analyser::finished(size_t index, int generation, const std::string* reply) {
  Lane& l = lanes_[index];
  if (l.generation != generation) return;
  const TrackPtr job = std::move(l.job);
  l.job.reset();
  l.idleSince = now_;
  // A pause as long as the work while a deck plays.
  if (playing_) l.restUntil = now_ + std::max(0.7, now_ - l.started);
  if (!reply) l.process.reset();
  if (!job) return;
  Json j;
  std::string err;
  const bool parsed = reply && om::json::parse(*reply, j, &err);
  if (parsed && j["ok"].asBool()) {
    Analysis a = parseAnalysis(j);
    a.tempo = l.tempo;
    a.key = l.key;
    library_.store(job->key, a);
  } else if (parsed && j["error"].asString() == "tooLong") {
    tooLong_.insert(job->key);
    if (const double d = j["duration"].asNumber(0); d > 0) library_.edit(job->key, [&](Known& k) { k.duration = d; });
  } else {
    failed_.insert(job->key);
    logLine("analysis: " + job->name + ": " + (parsed ? j["error"].asString() : "the helper stopped"));
  }
  if (remaining_ > 0 && !l.urgent) remaining_--;
  if (onDone) onDone(job);
}

void Analyser::convert(const std::string& path, std::function<void(const std::string& wav, const std::string& error)> done) {
  auto c = std::make_unique<Conversion>();
  Conversion* raw = c.get();
  c->wav = sys::join(temp_, format("track-%d-%.0f.wav", ++conversionId_, sys::unixTime()));
  c->done = std::move(done);
  sys::ProcessOptions o;
  o.exe = exe_;
  o.args = {"--analyse"};
  o.line = [raw](const std::string& line) { raw->reply = line; };
  o.errorLine = [](const std::string&) {};
  o.exit = [this, raw, alive = alive_](int) {
    main_.post([this, raw, alive] {
      if (!*alive) return;
      const auto it = std::find_if(conversions_.begin(), conversions_.end(), [&](const auto& x) { return x.get() == raw; });
      if (it == conversions_.end()) return;
      const std::unique_ptr<Conversion> ended = std::move(*it);
      conversions_.erase(it);
      Json j;
      std::string err;
      const bool ok = om::json::parse(ended->reply, j, &err) && j["ok"].asBool();
      ended->done(ok ? ended->wav : "", ok ? "" : (j["error"].isString() ? j["error"].asString() : "io"));
    });
  };
  std::string err;
  conversions_.push_back(std::move(c));
  raw->process = sys::start(o, &err);
  if (!raw->process) {
    logLine("conversion: " + err);
    const auto fail = std::move(raw->done);
    conversions_.pop_back();
    fail("", "io");
    return;
  }
  std::string request = "{\"convert\":";
  om::json::appendQuoted(request, path);
  request += ",\"to\":";
  om::json::appendQuoted(request, raw->wav);
  raw->process->write(request + "}\n");
  raw->process->closeInput();
}

}  // namespace omapp
