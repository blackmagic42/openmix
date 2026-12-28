// What can be done on a deck: transport, sync, tempo, grid, key, pads, loops, scratch.
#include <algorithm>
#include <cmath>

#include "control/controllers.h"
#include "om/grid.h"
#include "ui/theme.h"
#include "view/app.h"

namespace omapp {

namespace {

std::string nth(int d) { return std::to_string(d + 1); }
// 0.25 -> "1/4", 2 -> "2"
std::string fraction(double v) { return v >= 1 ? fixed(v, 0) : "1/" + fixed(std::round(1 / v), 0); }
double rounded(double v, double scale) { return std::round(v * scale) / scale; }

}  // namespace

const std::array<PadFx, kPads> kPadFx = {{
    {"ROLL ½", PadFx::Roll, {om::FxType::Roll, 0.5, 0.9}, 0},
    {"SWEEP", PadFx::Unit, {om::FxType::Filter, 4, 0.9}, 0},
    {"FLANGER", PadFx::Unit, {om::FxType::Flanger, 2, 0.85}, 1},
    {"TRANS", PadFx::Unit, {om::FxType::Trans, 0.5, 1}, 0},
    {"V.BRAKE", PadFx::Brake, {}, 1},
    {"ECHO ¼", PadFx::Unit, {om::FxType::Echo, 0.25, 0.7}, 0.2},
    {"ECHO ½", PadFx::Unit, {om::FxType::Echo, 0.5, 0.7}, 0.2},
    {"MT DELAY", PadFx::Unit, {om::FxType::MtDelay, 0.5, 0.75}, 0.25},
    {"REVERB", PadFx::Unit, {om::FxType::Reverb, 1, 0.75}, 0.45},
    {"BACKSPIN", PadFx::Backspin, {}, 1},
}};

void App::setActive(int d) { active = std::clamp(d, 0, deckCount - 1); }

void App::pressedIn(int d, const Rect& r) {
  const Event* const e = ui.pending();
  if (e && e->type == Event::Press && r.contains(ui.mx, ui.my) && !ui.menuOpen() && !ui.dialogOpen()) setActive(d);
}

void App::setDeckCount(int n) {
  deckCount = n;
  active = std::min(active, n - 1);
  settings.setNumber("deckCount", n);
  for (int d = n; d < kDecks; d++) {  // a deck that cannot be seen neither plays nor keeps an effect
    if (deck(d).playing) deck(d).pause();
    if (at(d).cutVolume >= 0) setVolume(d, at(d).cutVolume);
    for (int player = -1; player < om::kNumFxUnits; player++) {
      if (selected(d, player)) selectDeck(d, player);
    }
  }
  flash(std::string(tr(n == 2 ? "deck_mode_2_status" : "deck_mode_4_status")));
}

// ---- transport ----------------------------------------------------------------------

void App::play(int d) {
  Deck& k = deck(d);
  if (!k.loaded) return;
  if (at(d).cueHeld) {  // PLAY while CUE is held: it goes on when CUE is released
    at(d).cueHeld = false;
    return;
  }
  k.togglePlay();
  if (k.playing && k.synced && mix.master() != d) mix.sync(d);
}

void App::cueDown(int d) {
  Deck& k = deck(d);
  setActive(d);
  if (!k.loaded) {
    flash(tr("cue_no_track", {{"n", nth(d)}}));
  } else if (k.playing) {
    k.cue();
    flash(tr("cue_return", {{"n", nth(d)}}));
  } else if (std::fabs(k.currentTime() - k.cuePoint) >= 0.02) {
    k.cue();
    flash(tr("cue_point_set", {{"n", nth(d)}}));
  } else {
    at(d).cueHeld = true;
    k.play();
    flash(tr("cue_preview", {{"n", nth(d)}}));
  }
}

void App::cueUp(int d) {
  if (!at(d).cueHeld) return;
  at(d).cueHeld = false;
  Deck& k = deck(d);
  k.pause();
  k.seek(k.cuePoint);
}

void App::sync(int d) {
  Deck& k = deck(d);
  if (k.synced) {  // again = let go, the tempo stays where it is
    k.setSynced(false);
    k.clearSyncBase();
    flash(tr("deck_sync_off_flash", {{"n", nth(d)}}));
  } else if (mix.master() == d && k.bpm() > 0) {
    k.setSynced(true);
    flash("Deck " + nth(d) + " — MASTER + SYNC");
  } else if (mix.sync(d)) {
    flash(tr("deck_synced_master", {{"n", nth(d)}}));
  } else if (k.bpm() > 0) {
    k.setSynced(true);
    flash(tr("sync_armed", {{"n", nth(d)}}));
  } else {
    flash(std::string(tr("sync_impossible_unknown_bpm")));
  }
}

void App::toggleMaster(int d) {
  mix.toggleMaster(d);
  flash(mix.masterIdx < 0 ? std::string(tr("master_auto")) : "Deck " + nth(mix.masterIdx) + " = MASTER");
}

// ---- tempo --------------------------------------------------------------------------

// The deck that sets the tempo of this one: the followers move with it.
int App::groupLeader(int d) const {
  if (!deck(d).synced) return d;
  const int m = mix.master();
  return m >= 0 && m != d && deck(m).playing && deck(m).bpm() > 0 ? m : d;
}

int App::tempoMaster() const {
  const auto timed = [this](int d) { return d >= 0 && deck(d).loaded && deck(d).bpm() > 0; };
  if (const int m = mix.master(); timed(m)) return m;
  for (int d = 0; d < kDecks; d++)
    if (deck(d).playing && timed(d)) return d;
  // The mix can also be prepared while every deck is paused.
  if (timed(active)) return active;
  for (int d = 0; d < kDecks; d++)
    if (timed(d)) return d;
  return -1;
}

// Without the jog nudge nor the correction of the sync.
double App::cleanTempo(int d) const {
  return controllers && controllers->bends().active(d) ? controllers->bends().base(d) : deck(d).baseTempo();
}

void App::putTempo(int d, double rate) {
  Deck& k = deck(d);
  rate = std::clamp(rate, om::kTempoMin, om::kTempoMax);
  if (isSet(k.syncBase)) k.setSyncBase(rate, rate);
  if (controllers) controllers->bends().rebase(d, rate);
  k.setTempo(rate * (k.synced && k.playing ? 1 + k.pllCorr : 1));
}

// Every loaded track goes to the tempo of the leader, paused or without SYNC too.
double App::setMixTempo(int m, double rate) {
  const Deck& lead = deck(m);
  rate = std::clamp(rate, om::kTempoMin, om::kTempoMax);
  const double bpm = lead.bpm() * rate;
  for (int d = 0; d < kDecks; d++) {
    const Deck& k = deck(d);
    if (d == m || !k.loaded || !(k.bpm() > 0)) continue;
    // The engine moves these ones itself, in the same block as the leader.
    if (k.synced && k.playing && lead.playing && m == mix.master()) continue;
    double follow = bpm / k.bpm();
    while (follow > om::kTempoMax) follow /= 2;
    while (follow < om::kTempoMin) follow *= 2;
    putTempo(d, follow);
  }
  putTempo(m, rate);
  return bpm;
}

void App::setTempo(int d, double rate) {
  if (d == tempoMaster()) {
    setMixTempo(d, rate);
    return;
  }
  Deck& k = deck(d);
  if (k.synced) {
    k.setSynced(false);
    k.clearSyncBase();
  }
  k.setTempo(rate);
}

void App::nudgeBpm(int d, double delta) {
  const int lead = groupLeader(d);
  Deck& k = deck(lead);
  if (!(k.bpm() > 0)) return;
  // On the step: 124.03 + 0.1 gives 124.1.
  const double step = std::fabs(delta), now = k.bpm() * cleanTempo(lead);
  const double tempo = std::clamp(std::round((now + delta) / step) * step / k.bpm(), om::kTempoMin, om::kTempoMax);
  if (lead == tempoMaster()) setMixTempo(lead, tempo);
  else putTempo(lead, tempo);
  flash(tr("tempo_nudge_status", {{"n", nth(lead)}, {"bpm", fixed(k.bpm() * tempo, 2)}}));
}

void App::scaleTempo(int d, double factor) {
  const int lead = groupLeader(d);
  if (!(deck(lead).bpm() > 0) || !(factor > 0)) return;
  const double tempo = cleanTempo(lead) * factor;
  if (lead == tempoMaster()) setMixTempo(lead, tempo);
  else putTempo(lead, tempo);
}

double App::masterBpm() const {
  const int m = tempoMaster();
  return m < 0 ? 0 : deck(m).bpm() * cleanTempo(m);
}

double App::heardBpm(int d) const {
  const Deck& k = deck(d);
  const int m = mix.master();
  const double own = k.bpm() * cleanTempo(d), lead = masterBpm();
  // A hand on the record stops it, not what it follows.
  if (!k.synced || m == d || !(k.playing || (m >= 0 && deck(m).playing))) return own;
  // Its beats are those of the leader, or one out of two: the same figures.
  for (const double b : {lead, lead / 2, lead * 2})
    if (b > 0 && std::abs(own / b - 1) < 0.03) return b;
  return own;
}

void App::nudgeMasterBpm(int direction) {
  const int m = tempoMaster();
  if (m < 0) {
    flash(std::string(tr("bpm_master_needs_track")));
    return;
  }
  const double target = std::clamp(deck(m).bpm() * cleanTempo(m) + direction * 0.5, 40.0, 220.0);
  const double bpm = setMixTempo(m, target / deck(m).bpm());
  std::string followers;
  for (int d = 0; d < kDecks; d++) {
    if (d != m && deck(d).loaded && deck(d).bpm() > 0) followers += (followers.empty() ? "" : " + ") + nth(d);
  }
  flash(tr("bpm_master_set", {{"bpm", fixed(bpm, 1)}, {"sync", followers.empty() ? "" : tr("bpm_master_sync_suffix", {{"decks", followers}})}}));
}

void App::cycleTempoRange(int d) {
  const double* const at0 = std::find(std::begin(kTempoRanges), std::end(kTempoRanges), at(d).tempoRange);
  setTempoRange(d, at0 + 1 < std::end(kTempoRanges) ? at0[1] : kTempoRanges[0]);
}

void App::setTempoRange(int d, double range) {
  at(d).tempoRange = range;
  settings.setNumber("tempoRange" + std::to_string(d), range);
  flash(tr("tempo_range_status", {{"n", nth(d)}, {"range", range == kTempoRanges[2] ? "WIDE" : "±" + fixed(range * 100, 0) + "%"}}));
}

void App::askBpm(int d) {
  const TrackPtr t = at(d).track;
  if (!t || !deck(d).loaded) return;
  const double bpm = deck(d).bpm();
  ask(tr("ask_real_bpm", {{"n", nth(d)}, {"bpm", bpm > 0 ? fixed(bpm, 2) : "?"}}), bpm > 0 ? fixed(bpm, 2) : "", [this, d, t](const std::string& text) {
    std::string s = text;
    std::replace(s.begin(), s.end(), ',', '.');
    const double v = std::atof(s.c_str());
    if (!(v >= 40 && v <= 260) || at(d).track != t) return;
    Deck& k = deck(d);
    k.grid.beats.clear();
    k.grid.gridShift = 0;
    k.grid.barAnchor = 0;
    k.grid.bpm = v;
    if (!isSet(k.grid.beatOffset)) k.grid.beatOffset = 0;
    k.setSynced(false);
    k.clearSyncBase();
    k.gridChanged(true);
    library.edit(t->key, [&](Known& f) {
      f.version = kAnalysisVersion;
      f.bpm = v;
      f.beats.clear();
      f.beatOffset = k.grid.beatOffset;
      f.gridShift.reset();
      f.barAnchor.reset();
      f.manualBpm = true;
    });
    flash(tr("bpm_corrected", {{"n", nth(d)}, {"bpm", fixed(v, 2)}}));
  });
}

// ---- beat grid ------------------------------------------------------------------------

// The beat under the needle becomes the first of a bar.
void App::gridHere(int d) {
  Deck& k = deck(d);
  if (!k.loaded || !(k.bpm() > 0)) {
    flash(std::string(tr("grid_need_bpm")));
    return;
  }
  const double t = k.currentTime();
  if (k.grid.hasDynamic()) {
    const double beat = std::round(om::grid::indexFracAt(k.grid, t, mix.gridOffset));
    k.grid.gridShift += t - om::grid::timeAtIndex(k.grid, beat, mix.gridOffset);
    k.grid.barAnchor = static_cast<int>(beat);
  } else {
    k.grid.beatOffset = t;
  }
  k.gridChanged(false);
  gridSaved(d);
  flash(tr("grid_realigned", {{"n", nth(d)}}));
}

void App::gridSaved(int d) {
  const TrackPtr t = at(d).track;
  if (!t) return;
  const om::BeatGrid& g = deck(d).grid;
  library.edit(t->key, [&](Known& f) {
    if (g.hasDynamic()) {
      f.gridShift = g.gridShift;
      f.barAnchor = g.barAnchor;
      f.manual = true;
    } else {
      if (f.bpm != g.bpm) f.manualBpm = true;
      f.version = kAnalysisVersion;
      f.bpm = g.bpm;
      f.beatOffset = g.beatOffset;
      f.manualOffset = true;
    }
  });
}

// Half or double the tempo: the grid was made on every other beat.
void App::gridScale(int d, double factor) {
  Deck& k = deck(d);
  const TrackPtr track = at(d).track;
  if (!track || !(k.bpm() > 0)) {
    flash(std::string(tr("grid_need_bpm")));
    return;
  }
  const double bpm = rounded(k.bpm() * factor, 1000);
  if (bpm < 40 || bpm > 320) return;
  std::vector<double>& beats = k.grid.beats;
  const bool dynamic = k.grid.hasDynamic();
  if (dynamic) {
    std::vector<double> next;
    int anchor = k.grid.barAnchor;
    if (factor > 1) {
      next.reserve(beats.size() * 2);
      for (size_t i = 0; i < beats.size(); i++) {
        next.push_back(beats[i]);
        if (i + 1 < beats.size()) next.push_back(rounded((beats[i] + beats[i + 1]) / 2, 1000));
      }
      anchor *= 2;
    } else {
      // The beats of the first of the bar are the ones to keep.
      const size_t parity = static_cast<size_t>(((anchor % 2) + 2) % 2);
      for (size_t i = parity; i < beats.size(); i += 2) next.push_back(beats[i]);
      anchor = static_cast<int>(std::floor(anchor / 2.0));
    }
    beats = std::move(next);
    k.grid.barAnchor = anchor;
  }
  k.grid.bpm = bpm;
  k.setSynced(false);
  k.clearSyncBase();
  k.gridChanged(true);
  library.edit(track->key, [&](Known& f) {
    f.version = kAnalysisVersion;
    f.bpm = bpm;
    f.manualBpm = true;
    if (dynamic) {
      f.beats = packBeats(beats);
      f.barAnchor = k.grid.barAnchor;
    }
  });
  flash(tr("grid_changed", {{"n", nth(d)}, {"bpm", fixed(bpm, 2)}, {"cmp", std::string(tr(factor > 1 ? "grid_tighter" : "grid_wider"))}}));
}

void App::gridShift(int d, double seconds) {
  Deck& k = deck(d);
  if (!k.loaded || !(k.bpm() > 0)) return;
  if (k.grid.hasDynamic()) k.grid.gridShift += seconds;
  else k.grid.beatOffset = std::max(0.0, (isSet(k.grid.beatOffset) ? k.grid.beatOffset : 0) + seconds);
  k.gridChanged(false);
}

void App::gridTune(int d, double bpm) {
  Deck& k = deck(d);
  if (!k.loaded || !(k.bpm() > 0) || k.grid.hasDynamic()) return;
  k.grid.bpm = std::clamp(k.grid.bpm + bpm, 40.0, 320.0);
  k.gridChanged(false);
  flash(tr("bpm_adjusted", {{"n", nth(d)}, {"bpm", fixed(k.grid.bpm, 3)}}));
}

// ---- key ------------------------------------------------------------------------------

void App::setKey(int d, int semitones) {
  if (deck(d).loaded) deck(d).setKey(semitones);
}

void App::keySync(int d) {
  Deck& k = deck(d);
  if (k.musicKey < 0) {
    flash(tr("keysync_not_analysed", {{"n", nth(d)}}));
    return;
  }
  const int m = mix.master();
  const int ref = m >= 0 && m != d ? deck(m).heardKey().code : kNoKey;
  if (ref < 0) {
    flash(tr("keysync_need_master", {{"n", nth(d)}, {"why", std::string(tr(m == d ? "keysync_is_master" : "keysync_no_ref"))}}));
    return;
  }
  // The key of the master, or its relative when one is major and the other minor.
  const bool minor = k.musicKey >= 12, refMinor = ref >= 12;
  const int root = ref % 12 + (minor == refMinor ? 0 : minor ? 9 : 3);
  int semis = ((root - k.musicKey % 12) % 12 + 12) % 12;
  if (semis > 6) semis -= 12;
  if (!k.keylock) toggleKeylock(d);
  k.setKey(semis);
  flash(tr("keysync_done", {{"n", nth(d)}, {"semis", (semis >= 0 ? "+" : "−") + std::to_string(std::abs(semis))}, {"key", camelotLabel(k.heardKey().code)}, {"mkey", camelotLabel(ref)}}));
}

void App::toggleKeylock(int d) {
  Deck& k = deck(d);
  k.setKeylock(!k.keylock);
  settings.setFlag("keylock" + std::to_string(d), k.keylock);
  flash(tr("keylock_status", {{"n", nth(d)}, {"state", k.keylock ? std::string(tr("keylock_on")) : "OFF"}}));
}

// ---- pads -----------------------------------------------------------------------------

void App::setPadMode(int d, PadMode mode) {
  DeckView& v = at(d);
  if (v.fxHeld >= 0) padRelease(d, v.fxHeld, PadMode::Fx);
  v.padMode = mode;
  if (mode == PadMode::Sampler) retrySamples();
}

void App::scalePads(int d, double factor) { at(d).padScale = std::clamp(at(d).padScale * factor, 0.25, 4.0); }

std::string App::padLabel(int d, int i, PadMode mode) const {
  const DeckView& v = view[static_cast<size_t>(d)];
  switch (mode) {
    case PadMode::Jump: {
      const double bars = kPadJumps[i] * v.padScale;
      return (bars < 0 ? "−" : "+") + fraction(std::fabs(bars));
    }
    case PadMode::Loop: return i == 0 ? "IN" : i == 1 ? "OUT" : i < 5 ? "✕" : fraction(kPadLoops[i] * v.padScale);
    case PadMode::Cue: return std::string(1, static_cast<char>('A' + i));
    case PadMode::Key: return (kPadKeys[i] < 0 ? "−" : "+") + std::to_string(std::abs(kPadKeys[i]));
    case PadMode::Fx: return kPadFx[static_cast<size_t>(i)].label;
    case PadMode::Sampler: break;
  }
  const Sample& s = samples[static_cast<size_t>(i)];
  return s.state == Sample::Empty ? std::string(tr("sampler_add_label")) : s.name;
}

void App::padPress(int d, int i, PadMode mode, int player) {
  if (i < 0 || i >= kPads) return;
  DeckView& v = at(d);
  Deck& k = deck(d);
  const auto pad = static_cast<size_t>(i);
  if (mode != PadMode::Sampler && !k.loaded) {
    flash(tr("cue_no_track", {{"n", nth(d)}}));
    return;
  }
  v.padUntil[pad] = now_ + 0.35;
  v.padColor[pad] = player >= 0 ? theme::kPlayer[player] : theme::kDeck[d];
  if (mode == PadMode::Sampler) {
    playSample(i);
    return;
  }
  setActive(d);
  switch (mode) {
    case PadMode::Jump: jump(d, kPadJumps[i] * v.padScale); break;
    case PadMode::Loop:
      if (i == 1 && k.looping) {
        flash(tr("gamepad_loop_stick", {{"n", nth(d)}}));
        break;
      }
      if (i == 0) loopIn(d);
      else if (i == 1) loopOut(d);
      else if (i < 5) k.exitLoop();
      else loop(d, kPadLoops[i] * v.padScale);
      if (i > 0) v.loopPlayer = k.looping ? player : -1;
      break;
    case PadMode::Cue: {
      const auto mark = static_cast<uint8_t>(player >= 0 ? 1 << player : 0);
      if (isSet(k.hotCues[pad])) {
        k.seek(k.hotCues[pad]);
        v.cuePlayers[pad] |= mark;  // the one who uses it shares it
      } else {
        setHotCue(d, i, snapped(k, k.currentTime()));
        v.cuePlayers[pad] = mark;
      }
      break;
    }
    case PadMode::Key: setKey(d, k.keyShift == kPadKeys[i] ? 0 : kPadKeys[i]); break;
    case PadMode::Fx: {
      if (v.fxHeld >= 0) padRelease(d, v.fxHeld, PadMode::Fx);
      v.fxHeld = i;
      const PadFx& fx = kPadFx[pad];
      if (fx.kind == PadFx::Roll) k.setPadRoll(fx.preset.beats);
      else if (fx.kind == PadFx::Brake) k.startSpin(om::SpinKind::VBrake);
      else if (fx.kind == PadFx::Backspin) k.startSpin(om::SpinKind::Backspin);
      else {
        mix.setPadFx(d, &fx.preset);
        k.setPadDryHold(fx.dry);
      }
      break;
    }
    case PadMode::Sampler: break;
  }
}

void App::padRelease(int d, int i, PadMode mode) {
  DeckView& v = at(d);
  if (mode != PadMode::Fx || v.fxHeld != i) return;
  v.fxHeld = -1;
  Deck& k = deck(d);
  switch (kPadFx[static_cast<size_t>(i)].kind) {
    case PadFx::Roll: k.setPadRoll(kNone); break;
    case PadFx::Brake:
    case PadFx::Backspin: k.stopSpin(); break;
    case PadFx::Unit:
      mix.setPadFx(d, nullptr);
      k.setPadDryHold(kNone);
      break;
  }
}

void App::padClear(int d, int i, PadMode mode) {
  if (mode == PadMode::Cue && deck(d).loaded && isSet(deck(d).hotCues[static_cast<size_t>(i)])) {
    setHotCue(d, i, kNone);
    at(d).cuePlayers[static_cast<size_t>(i)] = 0;
    flash(tr("hotcue_cleared", {{"n", nth(d)}, {"letter", std::string(1, static_cast<char>('A' + i))}, {"d", nth(d)}}));
  } else if (mode == PadMode::Sampler) {
    Sample& s = samples[static_cast<size_t>(i)];
    if (s.state == Sample::Empty) return;
    mix.clearSample(i);
    s = {};
    saveSamples();
  }
}

double App::snapped(const Deck& k, double t) const {
  if (k.grid.hasDynamic()) return std::max(0.0, om::grid::timeAtIndex(k.grid, std::round(om::grid::indexFracAt(k.grid, t, mix.gridOffset)), mix.gridOffset));
  if (!k.grid.hasFixed()) return std::max(0.0, t);
  const double period = 60 / k.grid.bpm;
  return std::max(0.0, k.grid.beatOffset + std::round((t - k.grid.beatOffset) / period) * period);
}

void App::jump(int d, double bars) {
  Deck& k = deck(d);
  if (!k.loaded || !(k.bpm() > 0)) return;
  const double t = k.currentTime();
  const double by = k.grid.hasDynamic()
                        ? om::grid::timeAtIndex(k.grid, om::grid::indexFracAt(k.grid, t, mix.gridOffset) + bars * 4, mix.gridOffset) - t
                        : bars * 4 * 60 / k.bpm();
  if (!k.looping) {
    k.jumpBy(by);
    return;
  }
  // In a loop, the loop is what moves.
  const double length = k.loopEnd - k.loopStart;
  const double start = std::clamp(k.loopStart + by, 0.0, std::max(0.0, k.duration - length)), moved = start - k.loopStart;
  if (moved == 0) return;
  const double beats = k.loopBeats;
  k.jumpBy(moved);
  k.setLoop(start, start + length);
  k.setLoopBeats(beats);
}

// ---- loops ----------------------------------------------------------------------------

std::string App::loopLength(const Deck& k) const {
  if (!(k.bpm() > 0)) return {};
  const double beats = (k.loopEnd - k.loopStart) * k.bpm() / 60;
  if (beats < 0.94) return tr("loop_length_fraction", {{"d", fixed(std::round(1 / beats), 0)}});
  const std::string n = fixed(std::round(beats), 0);
  return n == "1" ? std::string(tr("loop_length_one_beat")) : tr("loop_length_beats", {{"n", n}});
}

void App::loop(int d, double beats) {
  Deck& k = deck(d);
  if (!k.loaded || !(k.bpm() > 0)) return;
  if (k.looping && k.loopBeats == beats) {
    k.exitLoop();
    return;
  }
  const double period = 60 / k.bpm(), G = mix.gridOffset;
  const bool dynamic = k.grid.hasDynamic();
  double start = k.looping ? k.loopStart : k.currentTime(), end = kNone;
  if (k.looping) {
    if (dynamic) end = om::grid::timeAtIndex(k.grid, om::grid::indexFracAt(k.grid, start, G) + beats, G);
  } else if (dynamic) {
    const double quarter = std::round(om::grid::indexFracAt(k.grid, start, G) * 4) / 4;
    start = std::max(0.0, om::grid::timeAtIndex(k.grid, quarter, G));
    end = om::grid::timeAtIndex(k.grid, quarter + beats, G);
  } else if (isSet(k.grid.beatOffset)) {
    start = std::max(0.0, k.grid.beatOffset + std::round((start - k.grid.beatOffset) / (period / 4)) * (period / 4));
  }
  k.setLoop(start, isSet(end) ? end : start + beats * period);
  k.setLoopBeats(beats);
}

void App::loopIn(int d) {
  Deck& k = deck(d);
  if (!k.loaded) return;
  if (k.looping) {
    loopHalve(d);
    return;
  }
  k.loopIn = snapped(k, k.currentTime());
  flash(tr("loop_in_set", {{"n", nth(d)}, {"time", timeText(k.loopIn)}}));
}

void App::loopOut(int d) {
  Deck& k = deck(d);
  if (!k.loaded) return;
  if (k.looping) {
    loopDouble(d);
    return;
  }
  if (!isSet(k.loopIn)) {
    flash(tr("loop_set_in_first", {{"n", nth(d)}}));
    return;
  }
  const double from = k.loopIn, to = snapped(k, k.currentTime());
  if (to <= from + 0.05) {
    flash(tr("loop_out_after_in", {{"n", nth(d)}}));
    return;
  }
  k.setLoop(from, to);
  if (k.bpm() > 0) k.setLoopBeats(std::round((to - from) * k.bpm() / 60));
  flash(tr("loop_extended", {{"n", nth(d)}, {"from", timeText(from)}, {"to", timeText(to)}}));
}

void App::loopHalve(int d) {
  Deck& k = deck(d);
  const double length = k.loopEnd - k.loopStart, beats = k.loopBeats;
  if (!k.looping) {
    flash(tr("loop_none_active", {{"n", nth(d)}}));
  } else if (length / 2 < (k.bpm() > 0 ? 60 / k.bpm() / 8 : 0.05)) {
    flash(tr("loop_at_minimum", {{"n", nth(d)}}));
  } else {
    k.setLoop(k.loopStart, k.loopStart + length / 2);
    k.setLoopBeats(beats / 2);
    flash(tr("loop_half", {{"n", nth(d)}, {"label", loopLength(k)}}));
  }
}

void App::loopDouble(int d) {
  Deck& k = deck(d);
  const double length = k.loopEnd - k.loopStart, beats = k.loopBeats;
  if (!k.looping) {
    flash(tr("loop_none_active", {{"n", nth(d)}}));
  } else if (k.loopStart + length * 2 > k.duration) {
    flash(tr("loop_exceeds_end", {{"n", nth(d)}}));
  } else {
    k.setLoop(k.loopStart, k.loopStart + length * 2);
    k.setLoopBeats(beats * 2);
    flash(tr("loop_double", {{"n", nth(d)}, {"label", loopLength(k)}}));
  }
}

// ---- a hand on the record -----------------------------------------------------------------

void App::scratchStart(int d) {
  Deck& k = deck(d);
  hand.wasPlaying = k.playing;
  hand.audible = scratchSound;
  if (k.playing) k.pause();
  if (hand.audible) k.scrubStart();
  mix.setJogHold(2 * kDecks, true);
}

void App::scratchMove(int d, double t) {
  Deck& k = deck(d);
  t = std::clamp(t, -om::kPreRollSec, k.duration);
  if (hand.audible) k.scrubMove(t);
  else k.seek(t);
}

void App::scratchEnd(int d, bool snap) {
  Deck& k = deck(d);
  if (hand.audible) k.scrubEnd();
  if (hand.wasPlaying) k.play();
  if (snap && snapRelease) mix.snapToRef(d);
  mix.setJogHold(2 * kDecks, false);
  mix.movedByHand(d);
}

void App::jumpTo(int d, double t) {
  Deck& k = deck(d);
  if (!k.loaded) return;
  if (keepBar) t = om::grid::barAlignedSeekTime(k.grid, k.currentTime(), t, mix.gridOffset);
  k.jumpBy(std::clamp(t, 0.0, k.duration) - k.currentTime());  // the sync takes the place that was chosen
}

}  // namespace omapp
