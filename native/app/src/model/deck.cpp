// One deck of the mix (see mix.h).
#include <cmath>

#include "model/mix.h"

namespace omapp {

using om::clampv;

Cmd Deck::command(const char* name) const {
  Cmd c(name);
  c.num("deck", index_);
  return c;
}

uint32_t Deck::send(const Cmd& c) { return mix_->client.send(c); }

double Deck::wrap(double t) const {
  if (looping && t > loopEnd) {
    const double len = loopEnd - loopStart;
    if (len > 0) t = loopStart + std::fmod(t - loopStart, len);
  }
  return clampv(t, -om::kPreRollSec, std::max(0.0, duration));
}

double Deck::positionAt(double t) const {
  if (!loaded) return 0;
  if (spinning) return std::min(duration, spinPlaying_ ? spinPos_ + (t - spinT0_) * tempo : spinPos_);
  return wrap(model_.value(t));
}

double Deck::currentTime() const { return positionAt(mix_->now()); }

// ---- what is loaded ---------------------------------------------------------

void Deck::attach(uint32_t id, double seconds, const om::BeatGrid& g) {
  loaded = true;
  loadId = id;
  duration = seconds;
  grid = g;
  if (grid.beats.size() <= 2) grid.beats.clear();
  gridDirty_ = beatsDirty_ = false;
  musicKey = kNoKey;
  hotCues.fill(kNone);
  cuePoint = 0;
  loopIn = kNone;
  wave.reset();
  playing = looping = scrubbing = spinning = rolling = false;
  loopStart = loopEnd = 0;
  loopBeats = kNone;
  tempo = 1;
  keyShift = 0;
  syncBase = syncRef = kNone;
  pllCorr = 0;
  stemsReady = stemsOn = false;
  stemGain.fill(1);
  peak = pcmReady = 0;
  endedAt = 0;
  model_ = {};
}

void Deck::clear() {
  attach(0, 0, {});
  loaded = false;
  synced = false;
}

// ---- transport ----------------------------------------------------------------

void Deck::jump(double t, uint32_t seq) {
  const double now = mix_->now();
  if (looping && (t < loopStart || t >= loopEnd)) {
    looping = false;
    loopBeats = kNone;
    loopGate_.mark(seq, now);
  }
  if (playing && !scrubbing) model_.jumpMoving(t, now, tempo);
  else model_.jumpStopped(t, now);
  transport_.mark(seq, now);
}

void Deck::play() {
  if (!loaded || playing) return;
  const double now = mix_->now();
  endedAt = 0;
  double from = positionAt(now);
  if (from >= duration - 0.01) from = 0;
  playing = true;
  model_.holdThenMove(from, now, tempo);
  transport_.mark(send(command("deck.play")), now);
}

void Deck::pause() {
  if (!playing) return;
  const double now = mix_->now();
  playing = false;
  rolling = false;
  model_.moveThenStop(now, now + mix_->leadEstimate());
  transport_.mark(send(command("deck.pause")), now);
}

void Deck::seek(double t) {
  if (!loaded) return;
  t = clampv(t, -om::kPreRollSec, duration);
  jump(t, send(command("deck.seek").num("t", t)));
}

void Deck::jumpBy(double by) {
  if (!loaded) return;
  const double t = currentTime() + by;
  if (!playing || scrubbing) return seek(t);
  jump(clampv(t, -om::kPreRollSec, duration), send(command("deck.jump").num("by", by)));
}

void Deck::cue() {
  if (!loaded) return;
  if (playing) {
    pause();
    seek(cuePoint);
  } else if (std::fabs(currentTime() - cuePoint) < 0.02) {
    seek(cuePoint);
  } else {
    setCuePoint(currentTime());
  }
}

void Deck::setCuePoint(double t) {
  cuePoint = t;
  send(command("deck.cuePoint").num("t", t));
}

void Deck::setTempo(double r, bool nudge) {
  r = clampv(r, om::kTempoMin, om::kTempoMax);
  if (r == tempo) return;
  const double now = mix_->now();
  tempo = r;
  if (playing) model_.setRate(now, r);
  Cmd c = command("deck.tempo");
  c.num("r", r);
  if (nudge) c.flag("nudge", true);
  tempoGate_.mark(send(c), now);
}

void Deck::setLoop(double start, double end) {
  if (!loaded) return;
  start = clampv(start, 0.0, duration);
  end = clampv(end, 0.0, duration);
  if (end - start < 0.01) return;
  const double now = mix_->now();
  looping = true;
  loopStart = start;
  loopEnd = end;
  const uint32_t seq = send(command("deck.loop").num("start", start).num("end", end));
  loopGate_.mark(seq, now);
  transport_.mark(seq, now);
}

void Deck::exitLoop() {
  if (!looping) return;
  const double now = mix_->now();
  const double at = positionAt(now);
  if (playing && model_.rate(now) != 0) model_.reanchor(now, at);
  looping = false;
  const uint32_t seq = send(command("deck.loopExit"));
  loopGate_.mark(seq, now);
  transport_.mark(seq, now);
  setLoopBeats(kNone);
}

void Deck::setLoopBeats(double beats) {
  if (beats == loopBeats || (!isSet(beats) && !isSet(loopBeats))) return;
  loopBeats = beats;
  loopGate_.mark(send(command("deck.loopBeats").numOrNull("beats", beats)), mix_->now());
}

void Deck::scrubStart() {
  if (!loaded || scrubbing) return;
  const double now = mix_->now();
  const double at = positionAt(now);
  scrubbing = true;
  model_.jumpStopped(at, now);
  transport_.mark(send(command("deck.scratch").str("phase", "start").num("t", at)), now);
}

void Deck::scrubMove(double t) {
  if (!loaded) return;
  if (!scrubbing) return seek(t);
  const double now = mix_->now();
  t = clampv(t, -om::kPreRollSec, duration);
  model_.jumpStopped(t, now);
  transport_.mark(send(command("deck.scratch").str("phase", "move").num("t", t)), now);
}

void Deck::scrubEnd() {
  if (!scrubbing) return;
  const double now = mix_->now();
  scrubbing = false;
  transport_.mark(send(command("deck.scratch").str("phase", "end").num("t", model_.value(now))), now);
}

void Deck::startSpin(om::SpinKind kind) {
  if (!loaded || spinning) return;
  const double now = mix_->now();
  spinPos_ = positionAt(now);
  spinT0_ = now;
  spinPlaying_ = playing;
  pause();
  spinning = true;
  send(command("deck.spin").str("kind", om::spinKindName(kind)));
}

void Deck::stopSpin() {
  if (!spinning) return;
  const double at = positionAt(mix_->now());
  spinning = false;
  send(command("deck.spin").str("kind", "none"));
  seek(spinPlaying_ ? at : std::max(0.0, at));
  if (spinPlaying_) play();
}

void Deck::setPadRoll(double beats) {
  send(command("deck.padRoll").numOrNull("beats", beats).num("mix", 1));
  if (isSet(beats)) {
    if (loaded && playing) send(command("deck.roll").num("beats", beats).num("mix", 1));
  } else {
    send(command("deck.rollStop").flag("immediate", false));
  }
}

// ---- sound ----------------------------------------------------------------------

void Deck::setVolume(double v) {
  v = clampv(v, 0.0, 1.0);
  if (v == volume) return;
  volume = v;
  send(command("deck.volume").num("v", v));
}

void Deck::setTrim(double v) {
  v = clampv(v, -1.0, 1.0);
  if (v == trim) return;
  trim = v;
  send(command("deck.trim").num("v", v));
}

void Deck::setEq(om::EqBand band, double v) {
  double& mine = band == om::EqBand::Low ? eqLow : (band == om::EqBand::Mid ? eqMid : eqHigh);
  v = clampv(v, -1.0, 1.0);
  if (v == mine) return;
  mine = v;
  send(command("deck.eq").str("band", om::eqBandName(band)).num("v", v));
}

void Deck::setColor(double v) {
  v = clampv(v, -1.0, 1.0);
  if (v == color) return;
  color = v;
  send(command("deck.color").num("v", v));
}

void Deck::setPfl(bool on) {
  if (on == pfl) return;
  pfl = on;
  send(command("deck.pfl").flag("on", on));
}

void Deck::setKey(int semitones) {
  semitones = clampv(semitones, -7, 7);
  if (semitones == keyShift) return;
  keyShift = semitones;
  send(command("deck.key").num("semi", semitones));
}

void Deck::setKeylock(bool on) {
  if (on == keylock) return;
  keylock = on;
  send(command("deck.keylock").flag("on", on));
}

void Deck::setPadDryHold(double dry) { send(command("deck.padDryHold").numOrNull("dry", dry)); }

void Deck::setStemsOn(bool on) {
  if (on == stemsOn || (on && !stemsReady)) return;
  stemsOn = on;
  send(command("deck.stemsOn").flag("on", on));
}

void Deck::setStemGain(om::Stem s, double v, double tau) {
  stemGain[static_cast<size_t>(s)] = v;
  send(command("deck.stemGain").str("stem", om::stemName(s)).num("v", v).num("tau", tau));
}

// ---- sync -------------------------------------------------------------------------

void Deck::setSynced(bool on) {
  if (on == synced) return;
  synced = on;
  syncGate_.mark(send(command("sync.arm").flag("on", on)), mix_->now());
}

void Deck::setSyncBase(double base, double ref) {
  if (!isSet(base) && !isSet(syncBase) && !isSet(ref) && !isSet(syncRef)) return;
  syncBase = base;
  syncRef = ref;
  syncGate_.mark(send(command("sync.base").numOrNull("base", base).numOrNull("ref", ref)), mix_->now());
}

void Deck::gridChanged(bool beats) {
  gridDirty_ = true;
  beatsDirty_ = beatsDirty_ || beats;
}

void Deck::sendGrid() {
  if (!gridDirty_) return;
  Cmd c = command("deck.grid");
  c.num("bpm", grid.bpm).numOrNull("beatOffset", grid.beatOffset).num("gridShift", grid.gridShift).num("barAnchor", grid.barAnchor);
  if (beatsDirty_) c.raw("beats", grid.beats.empty() ? "null" : numbers(grid.beats));
  gridDirty_ = beatsDirty_ = false;
  if (loaded) send(c);
}

// ---- the engine's state -------------------------------------------------------------

bool Deck::adopt(const om_state& st, double now, bool fresh) {
  const auto i = static_cast<size_t>(index_);
  const om_deck_state& d = st.decks[i];
  if (syncGate_.open(st.ack, now)) {
    synced = st.sync.synced[i] != 0;
    syncBase = st.sync.sync_base[i];
    syncRef = st.sync.sync_ref[i];
    pllCorr = st.sync.pll_corr[i];
  }
  const bool open = transport_.open(st.ack, now);
  bool ended = false;
  if (d.ended_count != endedSeen_) {
    endedSeen_ = d.ended_count;
    ended = loaded && d.load_id == loadId && open && !d.playing;
  }
  if (!loaded || d.load_id != loadId) return false;
  peak = d.peak;
  pcmReady = d.pcm_ready;
  if (tempoGate_.open(st.ack, now)) tempo = d.tempo;
  if (loopGate_.open(st.ack, now)) {
    looping = d.looping != 0;
    loopStart = d.loop_start;
    loopEnd = d.loop_end;
    loopBeats = d.loop_beats;
  }
  if (scrubbing || !open) {
    stale_ = true;
    return false;
  }
  playing = d.playing != 0;
  rolling = d.rolling != 0;
  if (fresh || stale_) {
    stale_ = false;
    double pos = d.pos;
    // The prediction counts the turns of a loop, the engine does not.
    const double len = loopEnd - loopStart;
    if (looping && len > 0 && model_.sameSegment(d.seg)) {
      const double turns = std::round((model_.value(st.t) - pos) / len);
      if (turns > 0) pos += turns * len;
    }
    model_.adopt({d.seg, d.anchor_t, st.t, pos, d.rate}, now, [this](double t) { return wrap(t); });
  }
  if (ended) endedAt = now;
  return ended;
}

}  // namespace omapp
