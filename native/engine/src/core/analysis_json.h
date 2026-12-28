// JSON of the musical analysis (owner: host), the same for a track loaded on
// a deck (track_loader.cpp) and for a file analysed alone (file_analysis.cpp):
// the tempo range of a request, the tempo and the key of an answer.
#pragma once

#include <utility>
#include <vector>

#include "om/analysis.h"
#include "om/json.h"

namespace om {
namespace core {

inline json::Value number(double v) { return json::Value::number(v); }

inline json::Value list(const std::vector<double>& v) {
  json::Value a = json::Value::array();
  for (const double x : v) a.push(number(x));
  return a;
}

// [lo, hi] in BPM; null leaves `out` as it is, anything else is refused.
inline bool parseTempoRange(const json::Value& v, TempoRange& out) {
  constexpr double kMinBpm = 20, kMaxBpm = 400;
  if (v.isNull()) return true;
  if (!v.isArray() || v.size() != 2) return false;
  const double lo = v.at(0).asNumber(0), hi = v.at(1).asNumber(0);
  if (!(lo >= kMinBpm && hi <= kMaxBpm && lo < hi)) return false;
  out.lo = lo;
  out.hi = hi;
  return true;
}

// null when nothing was found.
inline json::Value tempoJson(const TempoResult& t) {
  if (!t.found) return json::Value();
  json::Value o = json::Value::object();
  o.set("bpm", number(t.bpm));
  o.set("beatOffset", number(t.beatOffset));
  o.set("beats", t.beats.empty() ? json::Value() : list(t.beats));
  o.set("barAnchor", number(t.barAnchor));
  o.set("rigid", json::Value::boolean(t.rigid));
  o.set("q", number(t.q));
  return o;
}

inline json::Value keyJson(const KeyResult& k) {
  if (!k.found) return json::Value();
  json::Value o = json::Value::object();
  o.set("code", number(k.code));
  o.set("confidence", number(k.confidence));
  o.set("score", number(k.score));
  o.set("tuning", number(k.tuning));
  return o;
}

}  // namespace core
}  // namespace om
