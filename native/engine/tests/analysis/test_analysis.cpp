// Tests of the track analysis (owner: analysis).
//  - analysis_matches_the_web_functions: against the references computed by
//    Chromium with the original bpm.js, key.js and waveform.js
//    (goldens/make_analysis_goldens.js, OM_GOLDEN_DIR): the grids and keys
//    saved in the libraries come from those functions, so everything but the
//    FFT of the key must be EQUAL, not close.
//  - the others need no reference: block sizes, limits, cancellation.
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

#include "analysis_signals.h"
#include "om/analysis.h"
#include "om_test.h"

namespace {

using namespace analysistest;
using om::json::Value;

double msSince(std::chrono::steady_clock::time_point t0) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

// Feeds a whole track in blocks of `block` frames.
void analyze(om::TrackAnalyzer& a, const Track& track, std::size_t block = 65536) {
  const std::size_t frames = static_cast<std::size_t>(track.frames());
  for (std::size_t i = 0; i < frames; i += block) a.appendStereo(&track.stereo[2 * i], std::min(block, frames - i));
  a.finish();
}

bool readFile(const std::string& path, std::string& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  return true;
}

// Differences of one case: all of them are printed, then the test fails.
class Report {
 public:
  explicit Report(std::string name) : name_(std::move(name)) {}

  void problem(const std::string& what) {
    if (++problems_ <= 10) std::printf("  %s: %s\n", name_.c_str(), what.c_str());
  }
  void compare(const std::string& what, double ours, double reference, double eps = 0) {
    if (std::fabs(ours - reference) <= eps) return;
    char line[200];
    std::snprintf(line, sizeof line, "%s = %.17g instead of %.17g", what.c_str(), ours, reference);
    problem(line);
  }
  void compare(const std::string& what, const std::vector<double>& ours, const Value& reference) {
    compare("number of " + what, static_cast<double>(ours.size()), static_cast<double>(reference.size()));
    for (std::size_t i = 0; i < std::min(ours.size(), reference.size()); i++) {
      if (ours[i] == reference.at(i).asNumber(NAN)) continue;
      compare(what + "[" + std::to_string(i) + "]", ours[i], reference.at(i).asNumber(NAN));
      return;  // the first one tells enough
    }
  }
  void compare(const std::string& what, const std::vector<float>& ours, const float* reference, std::size_t count) {
    compare("bins of " + what, static_cast<double>(ours.size()), static_cast<double>(count));
    std::size_t different = 0, first = 0;
    double worst = 0;
    for (std::size_t i = 0; i < std::min(ours.size(), count); i++) {
      if (ours[i] == reference[i]) continue;
      if (different++ == 0) first = i;
      worst = std::max(worst, std::fabs(static_cast<double>(ours[i]) - static_cast<double>(reference[i])));
    }
    if (!different) return;
    char line[200];
    std::snprintf(line, sizeof line, "%s: %zu of %zu bins differ (first %zu: %.9g instead of %.9g, at most %.3g)",
                  what.c_str(), different, count, first, static_cast<double>(ours[first]),
                  static_cast<double>(reference[first]), worst);
    problem(line);
  }
  int problems() const { return problems_; }

 private:
  std::string name_;
  int problems_ = 0;
};

void compareTempo(Report& r, const om::TempoResult& t, const Value& ref) {
  r.compare("tempo found", t.found, !ref.isNull());
  if (!t.found || ref.isNull()) return;
  r.compare("bpm", t.bpm, ref["bpm"].asNumber(NAN));
  r.compare("beatOffset", t.beatOffset, ref["beatOffset"].asNumber(NAN));
  r.compare("beats", t.beats, ref["beats"]);
  r.compare("barAnchor", t.barAnchor, ref["barAnchor"].asNumber(NAN));
  r.compare("rigid", t.rigid, ref["rigid"].asBool());
  r.compare("q", t.q, ref["q"].asNumber(NAN));
}

void compareKey(Report& r, const om::KeyResult& k, const Value& ref) {
  r.compare("key found", k.found, !ref.isNull());
  if (!k.found || ref.isNull()) return;
  r.compare("key", k.code, ref["code"].asNumber(NAN));
  r.compare("tuning", k.tuning, ref["tuning"].asNumber(NAN));
  // the FFT is not the same one: the scores agree, not their last bits
  r.compare("key score", k.score, ref["score"].asNumber(NAN), 1e-6);
  r.compare("key confidence", k.confidence, ref["confidence"].asNumber(NAN), 1e-6);
}

bool sameTempo(const om::TempoResult& a, const om::TempoResult& b) {
  return a.found == b.found && a.bpm == b.bpm && a.beatOffset == b.beatOffset && a.beats == b.beats &&
         a.barAnchor == b.barAnchor && a.rigid == b.rigid && a.q == b.q;
}
bool sameKey(const om::KeyResult& a, const om::KeyResult& b) {
  return a.found == b.found && a.code == b.code && a.confidence == b.confidence && a.score == b.score &&
         a.tuning == b.tuning;
}

}  // namespace

OM_TEST(analysis_matches_the_web_functions) {
  const std::string manifestPath = omtest::goldenPath("analysis/manifest.json");
  if (manifestPath.empty()) OM_SKIP("OM_GOLDEN_DIR is not set");
  std::string text, err;
  if (!readFile(manifestPath, text)) OM_SKIP("no analysis references (make_analysis_goldens.js)");
  Value manifest;
  OM_CHECK(om::json::parse(text, manifest, &err));
  const std::string only = omtest::envString("OM_ANALYSIS_ONLY");  // substring of the case names
  int problems = 0, cases = 0;
  double passMs = 0, tempoMs = 0, keyMs = 0, jsMs = 0;
  for (const Value& nameValue : manifest["cases"].items()) {
    const std::string& name = nameValue.asString();
    if (!only.empty() && name.find(only) == std::string::npos) continue;
    Report report(name);
    Value ref;
    if (!readFile(omtest::goldenPath("analysis/" + name + ".json"), text) || !om::json::parse(text, ref, &err)) {
      report.problem("unreadable reference");
      problems++;
      continue;
    }
    const Track track = synthesize(specFromJson(ref["spec"]));
    report.compare("checksum of the signal", track.checksum, ref["checksum"].asNumber(NAN));

    auto t0 = std::chrono::steady_clock::now();
    om::TrackAnalyzer a(track.rate);
    analyze(a, track);
    const double pass = msSince(t0);
    om::TempoRange range;
    if (!ref["range"].isNull()) range = {ref["range"]["lo"].asNumber(0), ref["range"]["hi"].asNumber(0)};
    t0 = std::chrono::steady_clock::now();
    const om::TempoResult tempo = a.tempo(range);
    const double tempoTime = msSince(t0);
    t0 = std::chrono::steady_clock::now();
    const om::KeyResult key = a.key();
    const double keyTime = msSince(t0);

    std::string raw;
    const std::size_t bins = static_cast<std::size_t>(ref["bins"].asNumber(0));
    if (!readFile(omtest::goldenPath("analysis/" + name + ".bands.f32"), raw) || raw.size() != bins * 3 * sizeof(float)) {
      report.problem("unreadable color bands");
    } else {
      std::vector<float> bands(bins * 3);
      std::memcpy(bands.data(), raw.data(), raw.size());
      report.compare("low", a.bands().low, bands.data(), bins);
      report.compare("mid", a.bands().mid, bands.data() + bins, bins);
      report.compare("high", a.bands().high, bands.data() + 2 * bins, bins);
    }
    compareTempo(report, tempo, ref["tempo"]);
    compareKey(report, key, ref["key"]);
    for (std::size_t i = 0; i < ref["imported"].size(); i++) {
      const Value& imported = ref["imported"].at(i);
      const om::GridAlignment g = om::alignImportedGrid(a.transients(), numbers(imported["beats"]));
      report.compare("shift of grid " + std::to_string(i), g.shift, imported["result"]["shift"].asNumber(NAN));
      report.compare("beats of grid " + std::to_string(i), g.beats, imported["result"]["beats"]);
    }

    const double js = ref["ms"]["tempo"].asNumber(0) + ref["ms"]["key"].asNumber(0) + ref["ms"]["bands"].asNumber(0);
    std::printf("  %-16s %6.1f s: pass %7.1f ms, tempo %7.1f ms, key %5.1f ms (JavaScript %7.1f ms)%s\n", name.c_str(),
                static_cast<double>(track.frames()) / track.rate, pass, tempoTime, keyTime, js,
                report.problems() ? "  <-- DIFFERENT" : "");
    passMs += pass;
    tempoMs += tempoTime;
    keyMs += keyTime;
    jsMs += js;
    problems += report.problems();
    cases++;
  }
  std::printf("  %d cases: pass %.0f ms, tempo %.0f ms, key %.0f ms (JavaScript %.0f ms)\n", cases, passMs, tempoMs, keyMs,
              jsMs);
  OM_CHECK(cases > 0);
  OM_CHECK_NEAR(problems, 0, 0);
}

OM_TEST(analysis_finds_a_club_track) {
  const Track track = synthesize(club(128, 0.35, 64, 44100));
  om::TrackAnalyzer a(track.rate);
  analyze(a, track);
  const om::TempoResult t = a.tempo();
  OM_CHECK(t.found && t.rigid && !t.cancelled);
  OM_CHECK(t.bpm == 128);
  OM_CHECK(t.beats.size() > 130);
  for (std::size_t i = 0; i < t.beats.size(); i++) {
    const double beat = 60.0 / 128;
    const double phase = (t.beats[i] - 0.35) / beat;
    OM_CHECK_NEAR((phase - std::round(phase)) * beat, 0, 0.006);
  }
  const om::KeyResult k = a.key();  // A C E
  OM_CHECK(k.found);
  OM_CHECK_NEAR(k.code, 9 + 12, 0);
  OM_CHECK_NEAR(k.tuning, 0, 0);
  OM_CHECK(a.bands().low.size() == 64 * om::BandPeaks::kPerSecond);
}

// The decoders deliver blocks of any size: not one bit may depend on it.
OM_TEST(analysis_does_not_depend_on_the_block_size) {
  for (const int rate : {8000, 11025, 44100, 48000, 96000}) {
    Spec spec = club(124, 0.2, 33.3, rate);
    spec.frames += 7;
    const Track track = synthesize(spec);
    om::TrackAnalyzer whole(track.rate);
    analyze(whole, track, static_cast<std::size_t>(track.frames()));
    const om::TempoResult tempo = whole.tempo();
    const om::KeyResult key = whole.key();
    OM_CHECK(tempo.found && key.found);
    for (const std::size_t block : {std::size_t{1}, std::size_t{2}, std::size_t{3}, std::size_t{7}, std::size_t{1000},
                                    std::size_t{4096}, std::size_t{65536}}) {
      om::TrackAnalyzer a(track.rate);
      analyze(a, track, block);
      OM_CHECK(a.bands().low == whole.bands().low);
      OM_CHECK(a.bands().mid == whole.bands().mid);
      OM_CHECK(a.bands().high == whole.bands().high);
      OM_CHECK(a.transients().peaks == whole.transients().peaks);
      if (block != 1 && block != 7 && block != 65536) continue;  // (the sweep is slow in Debug)
      OM_CHECK(sameTempo(a.tempo(), tempo));
      OM_CHECK(sameKey(a.key(), key));
    }
  }
}

OM_TEST(analysis_parts_can_be_left_out) {
  const Track track = synthesize(club(126, 0.1, 32, 44100));
  om::TrackAnalyzer all(track.rate);
  analyze(all, track);
  for (int part = 0; part < 3; part++) {
    om::TrackAnalysisOptions o;
    o.bands = part == 0;
    o.tempo = part == 1;
    o.key = part == 2;
    om::TrackAnalyzer a(track.rate, o);
    analyze(a, track);
    OM_CHECK(a.bands().low == (part == 0 ? all.bands().low : std::vector<float>()));
    OM_CHECK(a.transients().peaks == (part == 1 ? all.transients().peaks : std::vector<float>()));
    OM_CHECK(sameTempo(a.tempo(), part == 1 ? all.tempo() : om::TempoResult()));
    OM_CHECK(sameKey(a.key(), part == 2 ? all.key() : om::KeyResult()));
  }
}

OM_TEST(analysis_of_nothing) {
  om::TrackAnalyzer empty(44100);
  empty.finish();
  OM_CHECK(empty.bands().low.size() == 1 && empty.bands().low[0] == 0);
  OM_CHECK(!empty.tempo().found && !empty.key().found);
  OM_CHECK(empty.transients().peaks.empty() && empty.transients().duration() == 0);

  for (const uint64_t frames : {uint64_t{1}, uint64_t{2}, uint64_t{88}, uint64_t{44100 * 3}, uint64_t{44100 * 40}}) {
    Track silence;
    silence.rate = 44100;
    silence.stereo.resize(static_cast<std::size_t>(frames) * 2);
    om::TrackAnalyzer a(silence.rate);
    analyze(a, silence);
    OM_CHECK(!a.tempo().found && !a.key().found);
    OM_CHECK_NEAR(static_cast<double>(a.bands().high.size()), std::ceil(static_cast<double>(frames) * 400 / 44100), 0);
    for (const float v : a.bands().high) OM_CHECK(v == 0);
  }
}

// Rates no real file has: no crash, no value that is not a number.
OM_TEST(analysis_of_extreme_rates) {
  for (const int rate : {0, 1, 400, 999, 4000, 7999, 384000, 768000}) {
    Track track;
    track.rate = rate;
    uint32_t s = 1;
    for (int i = 0; i < 2 * std::max(1, rate) * (rate > 100000 ? 2 : 12); i++) {
      s ^= s << 13;
      s ^= s >> 17;
      s ^= s << 5;
      track.stereo.push_back(static_cast<float>(static_cast<int32_t>(s) / 2147483648.0));
    }
    om::TrackAnalyzer a(track.rate);
    analyze(a, track, 1777);
    const om::TempoResult t = a.tempo();
    OM_CHECK(std::isfinite(t.bpm) && std::isfinite(t.beatOffset));
    OM_CHECK(std::isfinite(a.key().confidence));
    OM_CHECK(a.bands().low.size() >= 1);
    for (const float v : a.bands().low) OM_CHECK(std::isfinite(v));
  }
}

OM_TEST(analysis_can_be_cancelled) {
  const Track track = synthesize(club(128, 0.35, 40, 44100));
  om::TrackAnalyzer a(track.rate);
  analyze(a, track);
  const std::atomic<bool> cancel{true};
  const om::TempoResult t = a.tempo({}, &cancel);
  OM_CHECK(t.cancelled && !t.found && t.beats.empty());
  const std::atomic<bool> keep{false};
  OM_CHECK(sameTempo(a.tempo({}, &keep), a.tempo()));
}

OM_TEST(analysis_realigns_an_imported_grid) {
  const Track track = synthesize(club(128, 0.35, 64, 44100));
  om::TrackAnalyzer a(track.rate);
  analyze(a, track);
  const std::vector<double> grid = every(0.35, 60.0 / 128, 64);
  auto moved = [&](double d) {
    std::vector<double> out = grid;
    for (double& t : out) t += d;
    return out;
  };
  for (const double d : {0.026, -0.026, 0.051, -0.051}) {
    const om::GridAlignment g = om::alignImportedGrid(a.transients(), moved(d));
    OM_CHECK_NEAR(g.shift, -d, 0.004);
    OM_CHECK(g.beats.size() == grid.size());
    OM_CHECK_NEAR(g.beats[10], grid[10], 0.004);
  }
  // already right, or after the end: the grid is given back as it was
  for (const double d : {0.0, 1000.0}) {
    const om::GridAlignment g = om::alignImportedGrid(a.transients(), moved(d));
    OM_CHECK(g.shift == 0 && g.beats == moved(d));
  }
  const std::vector<double> nonsense = {-1e300, 1e300, std::numeric_limits<double>::infinity(), NAN, 0, 1, 2, 3, 4};
  OM_CHECK(om::alignImportedGrid(a.transients(), nonsense).shift == 0);
  OM_CHECK(om::alignImportedGrid(om::TransientEnvelope(), grid).shift == 0);
}

OM_TEST(analysis_key_from_chroma) {
  // C E G on every tonic, then C Eb G
  for (int minor = 0; minor < 2; minor++) {
    for (int tonic = 0; tonic < 12; tonic++) {
      double chroma[12] = {};
      chroma[tonic] = 1;
      chroma[(tonic + (minor ? 3 : 4)) % 12] = 0.8;
      chroma[(tonic + 7) % 12] = 0.9;
      const om::KeyResult k = om::keyFromChroma(chroma);
      OM_CHECK_NEAR(k.code, tonic + 12 * minor, 0);
      OM_CHECK(k.found && k.confidence > 0 && k.score > 0.5);
    }
  }
  const double flat[12] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
  const om::KeyResult k = om::keyFromChroma(flat);  // nothing stands out: the minor bias alone
  OM_CHECK_NEAR(k.code, 12, 0);
  OM_CHECK_NEAR(k.confidence, 0, 0);
}
