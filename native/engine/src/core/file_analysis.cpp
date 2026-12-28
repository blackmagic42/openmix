// Analysis of an audio file on its own (owner: host): see om/file_analysis.h.
#include "om/file_analysis.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <memory>
#include <new>
#include <utility>

#include "analysis_json.h"
#include "om/formats.h"
#include "om/track_decode.h"

namespace om {

namespace {
using core::number;
constexpr int kMaxColumns = 4096;
constexpr int kUsualRate = 48000, kLowestUsualRate = 32000;  // analysed as they are between the two
}  // namespace

std::vector<PreviewColumn> previewColumns(const WaveformEnvelope& wave, const BandPeaks& bands, int count) {
  const size_t length = std::min(wave.top.size(), wave.bottom.size());
  const size_t colored = std::min({length, bands.low.size(), bands.mid.size(), bands.high.size()});
  if (!length || count <= 0) return {};
  std::vector<PreviewColumn> columns(static_cast<size_t>(count));
  const auto slice = [&](int x) { return static_cast<size_t>(static_cast<double>(x) / count * static_cast<double>(length)); };
  for (int x = 0; x < count; x++) {
    PreviewColumn& c = columns[static_cast<size_t>(x)];
    const size_t from = slice(x), to = std::min(length, std::max(from + 1, slice(x + 1)));
    double low = 0, mid = 0, high = 0;
    for (size_t k = from; k < to; k++) {
      c.top = std::max(c.top, wave.top[k]);
      c.bottom = std::min(c.bottom, wave.bottom[k]);
      if (k >= colored) continue;
      low += bands.low[k];
      mid += bands.mid[k];
      high += bands.high[k];
    }
    const double most = std::max({low, mid, high, 1e-6});
    const auto share = [&](double v) { return static_cast<uint8_t>(std::floor(v / most * 255 + 0.5)); };
    c.r = share(low);
    c.g = share(mid);
    c.b = share(high);
  }
  return columns;
}

bool parseFileAnalysis(std::string_view text, FileAnalysisRequest& out, std::string* err) {
  auto refuse = [&](const char* why) {
    if (err) *err = why;
    return false;
  };
  json::Value v;
  if (!json::parse(text, v, err)) return false;
  if (!v.isObject()) return refuse("an analysis must be an object");
  FileAnalysisRequest r;
  r.path = v["path"].asString();
  if (r.path.empty() || r.path.find('\0') != std::string::npos) return refuse("bad path");
  const double columns = v["columns"].asNumber(0);
  if (!(columns >= 0 && columns <= kMaxColumns && columns == std::floor(columns))) return refuse("bad columns");
  r.columns = static_cast<int>(columns);
  r.tempo = v["tempo"].asBool(true);
  r.key = v["key"].asBool(true);
  if (!core::parseTempoRange(v["range"], r.range)) return refuse("bad tempo range");
  r.maxSeconds = v["maxSeconds"].asNumber(0);
  if (!(r.maxSeconds >= 0)) return refuse("bad maxSeconds");
  out = std::move(r);
  return true;
}

FileAnalysis analyseFile(const FileAnalysisRequest& r, const std::atomic<bool>* cancel) {
  FileAnalysis out;
  auto fail = [&](DecodeError error, std::string message) {
    out.error = error;
    out.message = std::move(message);
    out.preview.clear();
    return std::move(out);
  };
  try {
    DecodeError error = DecodeError::None;
    std::string message;
    const std::unique_ptr<IAudioFileReader> reader = openAudioReader(r.path, &error, &message);
    if (!reader) return fail(error, std::move(message));
    out.sampleRate = reader->sampleRate();
    out.channels = reader->sourceChannels();
    out.bits = reader->bitsPerSample();
    const int rate = out.sampleRate >= kLowestUsualRate && out.sampleRate <= kUsualRate ? out.sampleRate : kUsualRate;
    const int64_t total = reader->totalFrames();
    const uint64_t frames = total > 0 ? resampledTrackFrames(static_cast<uint64_t>(total), out.sampleRate, rate) : 0;
    if (!frames) return fail(DecodeError::Unsupported, "empty file");
    out.duration = static_cast<double>(frames) / rate;
    if (r.maxSeconds > 0 && out.duration > r.maxSeconds) {
      out.tooLong = true;
      return out;
    }

    TrackAnalysisOptions wanted;
    wanted.bands = r.columns > 0;
    wanted.tempo = r.tempo;
    wanted.key = r.key;
    TrackAnalyzer analyzer(rate, wanted);
    TrackDecodeOptions options;
    options.targetRate = rate;
    options.fine = false;
    options.maxFrames = options.reserveFrames = options.exactFrames = frames;
    TrackDecodeResult decoded = decodeTrackStream(*reader, options, [&](const float* stereo, size_t count, uint64_t) {
      analyzer.appendStereo(stereo, count);
      return DecodeError::None;
    }, cancel);
    if (!decoded.ok()) return fail(decoded.error, std::move(decoded.message));
    analyzer.finish();
    if (r.columns > 0) out.preview = previewColumns(decoded.waveform, analyzer.bands(), r.columns);
    if (r.tempo) out.tempo = analyzer.tempo(r.range, cancel);
    if (cancel && cancel->load(std::memory_order_relaxed)) return fail(DecodeError::Cancelled, "");
    if (r.key) out.key = analyzer.key();
    return out;
  } catch (const std::bad_alloc&) {
    return fail(DecodeError::OutOfMemory, "");
  } catch (const std::exception& e) {
    return fail(DecodeError::Internal, e.what());
  }
}

std::string fileAnalysisJson(const FileAnalysis& a) {
  json::Value o = json::Value::object();
  o.set("ok", json::Value::boolean(a.ok()));
  if (!a.ok()) {
    o.set("error", json::Value::string(a.tooLong ? "tooLong" : decodeErrorName(a.error)));
    o.set("message", json::Value::string(a.message));
  }
  o.set("duration", number(a.duration));
  o.set("sampleRate", number(a.sampleRate));
  o.set("channels", number(a.channels));
  o.set("bits", number(a.bits));
  if (!a.ok()) return json::stringify(o);
  json::Value preview;
  if (!a.preview.empty()) {
    json::Value top = json::Value::array(), bottom = json::Value::array(), color = json::Value::array();
    for (const PreviewColumn& c : a.preview) {
      top.push(number(c.top));
      bottom.push(number(c.bottom));
      color.push(number(c.r << 16 | c.g << 8 | c.b));
    }
    preview = json::Value::object();
    preview.set("top", std::move(top));
    preview.set("bottom", std::move(bottom));
    preview.set("color", std::move(color));
  }
  o.set("preview", std::move(preview));
  o.set("tempo", core::tempoJson(a.tempo));
  o.set("key", core::keyJson(a.key));
  return json::stringify(o);
}

}  // namespace om
