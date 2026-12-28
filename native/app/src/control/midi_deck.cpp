// Port of the MIDI actions and feedback of app.js. All methods run on the
// interface thread; `now` is the steady clock used by MidiManager.
#include "control/midi_deck.h"

#include <algorithm>
#include <cmath>
#include <iterator>

#include "cloud/soundcloud.h"
#include "om/grid.h"
#include "sys/tasks.h"

namespace omapp {
namespace {

constexpr double kJogSecondsPerTick = 1.8 / 7200;  // 7200 ticks per 33⅓ rpm revolution
constexpr int kPadChannels[4] = {7, 9, 11, 13};
constexpr int kSelectNotes[4] = {29, 31, 28, 20};
constexpr double kFxBeats[] = {0.25, 0.5, 0.75, 1, 2, 4, 8, 16, 32};

bool validDeck(int deck) { return deck >= 0 && deck < kDecks; }
std::string nth(int deck) { return std::to_string(deck + 1); }

}  // namespace

// ---- shared tempo bends ---------------------------------------------------------------

void TempoBends::begin(int deck, bool suspendSync) {
  if (!validDeck(deck)) return;
  Bend& bend = bends_[static_cast<size_t>(deck)];
  Deck& k = app_.deck(deck);
  if (!bend.active) {
    bend.active = true;
    bend.synced = k.synced;
    bend.tempo = k.synced && isSet(k.syncBase) ? k.syncBase : k.tempo;
    bend.correction = k.synced ? 1 + k.pllCorr : 1;
  }
  if (suspendSync) k.setSynced(false);
  app_.mix.setJogHold(deck, true);
}

void TempoBends::set(int deck, double tempo) {
  if (active(deck)) app_.deck(deck).setTempo(tempo * bends_[static_cast<size_t>(deck)].correction, true);
}

void TempoBends::rebase(int deck, double tempo) {
  if (active(deck)) bends_[static_cast<size_t>(deck)].tempo = tempo;
}

void TempoBends::release(int deck) {
  if (!validDeck(deck)) return;
  Bend& bend = bends_[static_cast<size_t>(deck)];
  if (!bend.active) return;
  Deck& k = app_.deck(deck);
  k.setTempo(bend.tempo * bend.correction);
  k.setSynced(bend.synced);
  bend.active = false;
  app_.mix.setJogHold(deck, false);
  app_.mix.movedByHand(deck);
}

void TempoBends::releaseAll() {
  for (int d = 0; d < kDecks; d++) release(d);
}

bool TempoBends::active(int deck) const { return validDeck(deck) && bends_[static_cast<size_t>(deck)].active; }
bool TempoBends::any() const {
  return std::any_of(bends_.begin(), bends_.end(), [](const Bend& bend) { return bend.active; });
}
double TempoBends::base(int deck) const { return validDeck(deck) ? bends_[static_cast<size_t>(deck)].tempo : 1; }

// ---- construction ----------------------------------------------------------------------

MidiDeck::MidiDeck(App& app, MidiManager& midi, TempoBends& bends) : app_(app), midi_(midi), bends_(bends) {
  tempoHintAt_.fill(-1000);
  bendUntil_.fill(-1000);
}

int MidiDeck::fxUnit() const { return std::clamp(fxTarget_ >= 0 ? fxTarget_ : app_.active, 0, kDecks - 1); }

// ---- buttons ----------------------------------------------------------------------------

void MidiDeck::midiPress(std::string_view action, int deck, bool on) {
  const int i = deck < 0 ? app_.active : deck;
  if (!validDeck(i)) return;
  Deck& k = app_.deck(i);
  if (action == "play") {
    if (on) {
      if (k.scrubbing) k.scrubEnd();
      app_.play(i);
    }
  } else if (action == "jogTouch") {
    if (!k.loaded) {
      if (on) app_.flash(tr("jog_no_track", {{"n", nth(i)}}));
      return;
    }
    if (on) {
      touchHeld_[static_cast<size_t>(i)] = true;
      beginScratch(i, false, now_);
    } else {
      touchHeld_[static_cast<size_t>(i)] = false;
      Scratch& scratch = scratches_[static_cast<size_t>(i)];
      if (scratch.active) scratch.releaseAt = now_ + 0.06;  // release-side debounce; the cut itself is instant
    }
  } else if (action == "select") {
    if (on) setFxTarget(i);
  } else if (action == "selectMaster") {
    if (on) setFxTarget(-2);
  } else if (action == "shift") {
    shift_ = on;
  } else if (action == "cueBack" || (action == "cue" && shift_)) {
    if (on && k.loaded) {
      k.pause();
      k.seek(0);
      app_.flash(tr("back_to_start", {{"n", nth(i)}}));
    }
  } else if (action == "cue") {
    if (on) {
      const int active = app_.active;
      app_.cueDown(i);
      app_.setActive(active);  // MIDI CUE does not select the deck.
    } else {
      app_.cueUp(i);
    }
  } else if (action == "sync") {
    if (on) app_.sync(i);
  } else if (action == "master") {
    if (on) app_.toggleMaster(i);
  } else if (action == "grid") {
    if (on) app_.gridHere(i);
  } else if (action == "load") {
    if (on) {
      const TrackPtr row = app_.browser->selectedTrack();
      if (row && row->playable()) app_.load(i, row);
      else if (row) {
        const Track::Kind kind = row->kind;
        if (kind == Track::Kind::Folder || kind == Track::Kind::Root || kind == Track::Kind::Playlist ||
            kind == Track::Kind::ScAccount || kind == Track::Kind::ScPlaylist) {
          app_.browser->enter(row);
        }
      }
    }
  } else if (action == "browsePush") {
    if (on) {
      const TrackPtr row = app_.browser->selectedTrack();
      if (!row) return;
      if (row->playable()) app_.flash(std::string(tr("track_selected_use_load")));
      else app_.browser->enter(row);
    }
  } else if (action == "browseBack") {
    if (on) {
      const bool soundCloudBack = app_.browser->mode() == Browser::Mode::SoundCloud && app_.soundCloud->up();
      if (!soundCloudBack) {
        if (app_.browser->mode() == Browser::Mode::Files && app_.browser->folder().empty()) app_.flash(std::string(tr("library_roots")));
        else app_.browser->up();
      }
    }
  } else if (action == "viewToggle") {
    if (on) {
      app_.libraryHidden = !app_.libraryHidden;
      app_.settings.setFlag("libraryHidden", app_.libraryHidden);
      app_.flash(std::string(tr(app_.libraryHidden ? "view_fullscreen_decks" : "view_library_shown")));
    }
  } else if (action == "padHotcue" || action == "padJump" || action == "padLoop" || action == "padKey" || action == "padFx" || action == "padSmp") {
    if (on) {
      const PadMode mode = action == "padHotcue" ? PadMode::Cue : action == "padJump" ? PadMode::Jump : action == "padLoop" ? PadMode::Loop
                           : action == "padKey" ? PadMode::Key : action == "padFx" ? PadMode::Fx : PadMode::Sampler;
      app_.setActive(i);
      app_.setPadMode(i, mode);
    }
  } else if (action == "loopIn") {
    if (on) app_.loopIn(i);
  } else if (action == "loopOut") {
    if (on) app_.loopOut(i);
  } else if (action == "reloop") {
    if (on) {
      if (k.looping) k.exitLoop();
      else if (k.loopEnd > k.loopStart && k.loopEnd > 0) k.setLoop(k.loopStart, k.loopEnd);
    }
  } else if (action == "loopHalf") {
    if (on) app_.loopHalve(i);
  } else if (action == "loopDouble") {
    if (on) app_.loopDouble(i);
  } else if (action == "cuePfl") {
    if (on) {
      k.setPfl(!k.pfl);
      app_.flash(tr(app_.phonesCard() >= 0 ? "headphone_cue_status" : "headphone_status", {{"n", nth(i)}, {"state", k.pfl ? "ON" : "OFF"}}));
    }
  } else if (action == "fxSelect") {
    if (on) {  // the lamp of the FX button follows the selector
      fxSide_ = deck >= 3 ? 1 : 0;
      fxSlotNote_[static_cast<size_t>(fxSide_)] = 71 + deck % 3;
    }
  } else if (action == "fxSlot") {
    if (on) {
      fxSide_ = deck >= 3 ? 1 : 0;
      fxSlotNote_[static_cast<size_t>(fxSide_)] = 71 + deck % 3;
      fxToggle();
    }
  } else if (action == "fxOn") {
    if (on) fxToggle();
  } else if (action == "keyUp" || action == "keyDn") {
    if (on) app_.setKey(i, k.keyShift + (action == "keyUp" ? 1 : -1));
  } else if (action == "bpmUp" || action == "bpmDn") {
    if (on) app_.nudgeMasterBpm(action == "bpmUp" ? 1 : -1);
  } else if (action == "fxPrev" || action == "fxNext") {
    if (on) fxCycleType(action == "fxNext" ? 1 : -1);
  } else if (action == "fxBeatsDn" || action == "fxBeatsUp") {
    if (on) {
      const int direction = action == "fxBeatsUp" ? 1 : -1;
      if (shift_) {
        fxCycleType(direction);
        return;
      }
      bool ok = false;
      if (fxTarget_ == -2) {
        ok = masterFxBeatsStep(direction);
      } else {
        FxUnit& unit = app_.mix.fx[static_cast<size_t>(fxUnit())];
        const double old = unit.beats;
        app_.nextFxBeats(fxUnit(), direction);
        ok = old != unit.beats;
      }
      beatFlash(direction > 0 ? 7 : 6, ok, now_);
    }
  } else if (action.starts_with("padDel")) {
    const int pad = action.size() == 7 ? action[6] - '1' : -1;
    if (on && pad >= 0 && pad < 8) app_.padClear(i, pad, app_.at(i).padMode);
  } else if (action.starts_with("pad")) {
    int pad = action.size() == 4 ? action[3] - '1' : -1;
    if (pad < 0 || pad >= 8) return;
    const PadMode mode = app_.at(i).padMode;
    pad = hardwarePad(mode, pad);
    if (pad < 0) return;
    if (mode == PadMode::Fx) {
      if (on) app_.padPress(i, pad, mode);
      else app_.padRelease(i, pad, mode);
    } else if (on) {
      app_.padPress(i, pad, mode);
    }
  }
}

int MidiDeck::hardwarePad(PadMode mode, int pad) {
  static constexpr int jump[8] = {3, 6, 2, 7, 1, 8, 0, 9};
  static constexpr int fx[8] = {0, 1, 2, 4, 5, 6, 8, 9};
  static constexpr int loop[8] = {5, 6, 7, 8, 9, 0, 1, 2};
  static constexpr int key[8] = {1, 2, 3, 4, 5, 6, 7, 8};
  if (mode == PadMode::Jump) return jump[pad];
  if (mode == PadMode::Fx) return fx[pad];
  if (mode == PadMode::Loop) return loop[pad];
  if (mode == PadMode::Key) return key[pad];
  return pad;
}

// ---- absolute controls -------------------------------------------------------------------

void MidiDeck::midiAbsolute(std::string_view action, int deck, double value) {
  const int i = deck < 0 ? app_.active : deck;
  if (!validDeck(i)) return;
  Deck& k = app_.deck(i);
  if (action == "volume") app_.setVolume(i, value);
  else if (action == "trim") k.setTrim(value * 2 - 1);
  else if (action == "eqHigh") k.setEq(om::EqBand::High, value * 2 - 1);
  else if (action == "eqMid") k.setEq(om::EqBand::Mid, value * 2 - 1);
  else if (action == "eqLow") k.setEq(om::EqBand::Low, value * 2 - 1);
  else if (action == "filter") k.setColor(value * 2 - 1);
  else if (action == "tempo") {
    const double range = app_.at(i).tempoRange;
    const double target = 1 + (value - 0.5) * 2 * range;
    const double current = k.tempo;
    const double now = now_;
    TempoPosition previous = tempoPrevious_[static_cast<size_t>(i)];
    tempoPrevious_[static_cast<size_t>(i)] = {true, target, now};
    if (k.synced) {
      // Only a continuous relative gesture moves a synced group; pickup never turns SYNC off.
      if (!previous.valid || now - previous.at > 0.2 || target == previous.value) return;
      app_.scaleTempo(i, target / previous.value);
      return;
    }
    const bool crossed = previous.valid && now - previous.at < 0.2 &&
                         ((previous.value <= current && current <= target) || (target <= current && current <= previous.value));
    if (std::fabs(target - current) > std::max(0.0015, 0.01 * range) && !crossed) {
      if (now - tempoHintAt_[static_cast<size_t>(i)] >= 0.5 && k.bpm() > 0) {
        tempoHintAt_[static_cast<size_t>(i)] = now;
        app_.flash(tr("tempo_gauge_status", {{"n", nth(i)}, {"at", fixed(k.bpm() * target, 1)}, {"to", fixed(k.bpm() * current, 1)}}));
      }
      return;
    }
    app_.setTempo(i, target);
  } else if (action == "crossfader") {
    app_.mix.setCrossfader(value);
  } else if (action == "masterVol") {
    app_.mix.setMasterVolume(value);
  } else if (action == "masterFilter") {
    app_.mix.setMasterFilter(value * 2 - 1);
  } else if (action == "fxLevel") {
    if (fxTarget_ == -2) app_.mix.setFxLevel(app_.mix.masterFx, value);
    else app_.mix.setFxLevel(app_.mix.fx[static_cast<size_t>(fxUnit())], value);
  }
}

// ---- platters and relative encoders --------------------------------------------------------

void MidiDeck::beginScratch(int deck, bool implicit, double now) {
  Scratch& scratch = scratches_[static_cast<size_t>(deck)];
  Deck& k = app_.deck(deck);
  if (scratch.active) {
    if (!implicit) scratch.implicit = false;
    scratch.releaseAt = -1;
    return;
  }
  scratch.active = true;
  scratch.implicit = implicit;
  scratch.wasPlaying = k.playing;
  scratch.audible = app_.scratchSound;
  scratch.pos = scratch.target = k.currentTime();
  scratch.frameAt = now;
  scratch.releaseAt = -1;
  scratch.lastBendAt = 0;
  if (k.playing) k.pause();
  if (scratch.audible) k.scrubStart();
  app_.mix.setJogHold(kDecks + deck, true);
  if (!implicit) app_.flash(tr("jog_routed", {{"n", nth(deck)}}));
}

void MidiDeck::releaseScratch(int deck, double now) {
  Scratch& scratch = scratches_[static_cast<size_t>(deck)];
  if (!scratch.active) return;
  Deck& k = app_.deck(deck);
  scratch.active = false;
  scratch.releaseAt = -1;
  if (scratch.audible) k.scrubEnd();
  k.seek(std::max(-om::kPreRollSec, scratch.target));
  if (scratch.wasPlaying) k.play();
  app_.mix.setJogHold(kDecks + deck, false);
  app_.mix.movedByHand(deck);
  // A freely spinning FLX6 keeps sending edge ticks. Until that stream pauses,
  // those ticks are inertia, not a new nudge.
  Coast& coast = coasts_[static_cast<size_t>(deck)];
  coast.active = true;
  coast.last = scratch.lastBendAt > 0 && now - scratch.lastBendAt < 0.2 ? scratch.lastBendAt : now;
  coast.until = now + 2.5;
  coast.count = coast.sum = 0;
}

void MidiDeck::releaseSideBend(int deck) {
  if (!bends_.active(deck)) return;
  bends_.release(deck);
  bendUntil_[static_cast<size_t>(deck)] = -1000;
}

void MidiDeck::midiRelative(std::string_view action, int deck, int delta, int cc) {
  if (action == "browseZoom") {
    app_.zoomWaves(delta > 0 ? 1 / 1.15 : 1.15);
    return;
  }
  if (action == "browse") {
    app_.browser->move(delta > 0 ? 1 : delta < 0 ? -1 : 0);
    return;
  }
  const int i = deck < 0 ? app_.active : deck;
  if (!validDeck(i) || delta == 0) return;
  Deck& k = app_.deck(i);
  if (!k.loaded) return;
  const double now = now_;
  if (action == "jogBend") {
    Scratch& scratch = scratches_[static_cast<size_t>(i)];
    if (scratch.active) {
      scratch.lastBendAt = now;
      return;
    }
    Coast& coast = coasts_[static_cast<size_t>(i)];
    if (coast.active) {
      if (now < coast.until && now - coast.last < 0.15) {
        coast.last = now;
        coast.count++;
        coast.sum += delta;
        return;
      }
      if (coast.count) {
        logLine("[midi] post-release inertia ignored on deck " + nth(i) + ": CC" + std::to_string(cc) + " ×" + std::to_string(coast.count));
      }
      coast.active = false;
    }
    if (!k.playing) {
      k.seek(std::max(-om::kPreRollSec, k.currentTime() + delta * kJogSecondsPerTick));
      return;
    }
    bends_.begin(i, false);
    // 0.0044 is the edge setting approved on the hardware.
    bends_.set(i, bends_.base(i) * (1 + std::clamp(delta, -8, 8) * 0.0044));
    bendUntil_[static_cast<size_t>(i)] = now + 0.16;
    return;
  }
  if (action != "jog") return;
  Scratch& scratch = scratches_[static_cast<size_t>(i)];
  if (!scratch.active) beginScratch(i, !touchHeld_[static_cast<size_t>(i)], now);
  scratch.target = std::clamp(scratch.target + delta * kJogSecondsPerTick, -om::kPreRollSec, k.duration);
  if (scratch.implicit && !touchHeld_[static_cast<size_t>(i)]) scratch.releaseAt = now + 0.25;
}

// ---- controller FX -------------------------------------------------------------------------

MidiDeck::FxState MidiDeck::currentFx() const {
  FxState state;
  if (app_.mix.masterFx.enabled) {
    const FxUnit& unit = app_.mix.masterFx;
    state = {true, true, 0, unit.type, unit.beats, unit.level};
    return state;
  }
  for (int u = 0; u < om::kNumFxUnits; u++) {
    const FxUnit& unit = app_.mix.fx[static_cast<size_t>(u)];
    if (!unit.enabled) continue;
    state = {true, false, u, unit.type, unit.beats, unit.level};
    break;
  }
  return state;
}

void MidiDeck::fxOff() {
  for (FxUnit& unit : app_.mix.fx) app_.mix.setFxOn(unit, false);
  app_.mix.setFxOn(app_.mix.masterFx, false);
  app_.mix.updateFxSends();
}

void MidiDeck::setFxTarget(int deck) {
  const FxState source = currentFx();
  fxTarget_ = deck;
  if (deck == -2) {
    const int master = app_.mix.master();
    if (master >= 0) app_.setActive(master);
  } else {
    app_.setActive(deck);
  }
  const bool already = deck == -2 ? source.valid && source.master : source.valid && !source.master && source.unit == deck;
  if (source.valid && !already) {
    fxOff();
    fxOnTarget(source);
    if (deck == -2) app_.flash(std::string(tr("channel_select_master_fx_follows")));
    else app_.flash(tr("channel_select_active_fx", {{"n", nth(deck)}}));
  } else {
    app_.flash(deck == -2 ? "CHANNEL SELECT — MASTER" : tr("channel_select_active", {{"n", nth(deck)}}));
  }
}

void MidiDeck::fxOnTarget(const FxState& source) {
  if (fxTarget_ == -2) {
    FxUnit& unit = app_.mix.masterFx;
    if (source.valid) {
      app_.mix.setFx(unit, source.type);
      app_.mix.setFxBeats(unit, source.beats);
      app_.mix.setFxLevel(unit, source.level);
    }
    app_.mix.setFxOn(unit, true);
    return;
  }
  const int u = fxUnit();
  FxUnit& unit = app_.mix.fx[static_cast<size_t>(u)];
  if (source.valid) {
    app_.mix.setFx(unit, source.type);
    app_.mix.setFxBeats(unit, source.beats);
    app_.mix.setFxLevel(unit, source.level);
  }
  // An empty routing made the controller's effect silent.
  app_.mix.fxAssign[u][u] = true;
  app_.mix.setFxOn(unit, true);
  app_.mix.updateFxSends();
}

void MidiDeck::fxToggle() {
  const bool on = fxTarget_ == -2 ? app_.mix.masterFx.enabled : app_.mix.fx[static_cast<size_t>(fxUnit())].enabled;
  if (on) {
    fxOff();
    app_.flash(std::string(tr("fx_off_platter")));
    return;
  }
  const FxState source = currentFx();
  fxOff();
  fxOnTarget(source);
  const double level = fxTarget_ == -2 ? app_.mix.masterFx.level : app_.mix.fx[static_cast<size_t>(fxUnit())].level;
  const std::string where = fxTarget_ == -2 ? "MASTER" : "deck " + nth(fxUnit());
  app_.flash(tr("fx_on_status", {{"where", where}, {"hint", level == 0 ? std::string(tr("fx_on_raise_hint")) : std::string()}}));
}

void MidiDeck::fxCycleType(int direction) {
  if (fxTarget_ == -2) {
    const int now = static_cast<int>(app_.mix.masterFx.type);
    app_.setMasterFxType(static_cast<om::FxType>((now + direction + om::kNumFxTypes) % om::kNumFxTypes));
  } else {
    app_.nextFxType(fxUnit(), direction);
  }
}

bool MidiDeck::masterFxBeatsStep(int direction) {
  const double current = app_.mix.masterFx.beats;
  const auto at = std::min_element(std::begin(kFxBeats), std::end(kFxBeats),
                                   [&](double a, double b) { return std::fabs(a - current) < std::fabs(b - current); });
  const int index = static_cast<int>(at - std::begin(kFxBeats));
  const int next = std::clamp(index + direction, 0, static_cast<int>(std::size(kFxBeats)) - 1);
  if (next == index) return false;
  app_.mix.setFxBeats(app_.mix.masterFx, kFxBeats[next]);
  app_.flash(tr("fx_master_duration", {{"val", beatsText(kFxBeats[next])}}));
  return true;
}

// ---- timed gestures ------------------------------------------------------------------------

void MidiDeck::update(double now) {
  now_ = now;
  midi_.tick(now);
  for (int d = 0; d < kDecks; d++) {
    Scratch& scratch = scratches_[static_cast<size_t>(d)];
    if (scratch.active) {
      const double dt = std::min(0.05, std::max(0.0, now - scratch.frameAt));
      scratch.frameAt = now;
      const double gap = scratch.target - scratch.pos;
      if (std::fabs(gap) > 0.00005) {
        // 15 ms only: MIDI arrives in bursts, but the hand must stay on the sound.
        scratch.pos += gap * (1 - std::exp(-dt / 0.015));
        Deck& k = app_.deck(d);
        if (scratch.audible) k.scrubMove(scratch.pos);
        else k.seek(scratch.pos);
      }
      if (scratch.releaseAt >= 0 && now >= scratch.releaseAt && !touchHeld_[static_cast<size_t>(d)]) releaseScratch(d, now);
    }
    if (bendUntil_[static_cast<size_t>(d)] > 0 && now >= bendUntil_[static_cast<size_t>(d)]) releaseSideBend(d);
  }
  updateBeatFlash(now);
  if (now >= nextLeds_) {
    nextLeds_ = now + 0.25;
    ledTick(now);
  }
  if (now >= nextFxLeds_) {
    nextFxLeds_ = now + 0.06;
    fxLedTick(now);
  }
  for (int d = 0; d < kDecks; d++) {
    midi_.setVu(d, std::min(1.0f, app_.at(d).meter.level), now);
    midi_.setLed(5, kSelectNotes[d], d == app_.active, now);
  }
}

void MidiDeck::stop(double now) {
  for (int d = 0; d < kDecks; d++) {
    if (scratches_[static_cast<size_t>(d)].active) releaseScratch(d, now);
    app_.cueUp(d);
    const int held = app_.at(d).fxHeld;
    if (held >= 0) app_.padRelease(d, held, PadMode::Fx);
    coasts_[static_cast<size_t>(d)].active = false;
    touchHeld_[static_cast<size_t>(d)] = false;
  }
  bends_.releaseAll();
  shift_ = false;
  flashNote_ = -1;
  midi_.allLedsOff(now);
}

bool MidiDeck::animated() const {
  if (!midi_.device().empty() || bends_.any() || flashNote_ >= 0) return true;
  return std::any_of(scratches_.begin(), scratches_.end(), [](const Scratch& scratch) { return scratch.active; });
}

// ---- LEDs and meters ------------------------------------------------------------------------

void MidiDeck::beatFlash(int note, bool ok, double now) {
  if (flashNote_ >= 0) {
    midi_.setLed(4, flashNote_, false, now);
    midi_.setLed(5, flashNote_, false, now);
  }
  flashNote_ = note;
  flashGood_ = ok;
  flashStep_ = 0;
  midi_.setLed(4, note, true, now);
  midi_.setLed(5, note, true, now);
  nextFlash_ = now + (ok ? 0.22 : 0.09);
}

void MidiDeck::updateBeatFlash(double now) {
  if (flashNote_ < 0 || now < nextFlash_) return;
  if (flashGood_) {
    midi_.setLed(4, flashNote_, false, now);
    midi_.setLed(5, flashNote_, false, now);
    flashNote_ = -1;
    return;
  }
  flashStep_++;
  const bool on = flashStep_ % 2 == 0;
  midi_.setLed(4, flashNote_, on, now);
  midi_.setLed(5, flashNote_, on, now);
  if (flashStep_ >= 6) {
    midi_.setLed(4, flashNote_, false, now);
    midi_.setLed(5, flashNote_, false, now);
    flashNote_ = -1;
  } else {
    nextFlash_ = now + 0.09;
  }
}

void MidiDeck::ledTick(double now) {
  const bool blink = static_cast<int>(std::floor(now / 0.8)) % 2 == 0;
  static constexpr int modeNotes[kPadModes] = {32, 109, 27, 111, 30, 34};
  static constexpr int padBases[kPadModes] = {32, 96, 0, -1, 16, 48};
  for (int d = 0; d < kDecks; d++) {
    const Deck& k = app_.deck(d);
    const DeckView& view = app_.at(d);
    const bool loaded = k.loaded;
    midi_.setLed(d, 11, k.playing || (loaded && blink), now);
    midi_.setLed(d, 14, loaded, now);
    midi_.setLed(d, 12, loaded, now);
    midi_.setLed(d, 88, k.synced, now);
    midi_.setLed(d, 92, app_.mix.master() == d, now);
    midi_.setLed(d, 84, k.pfl, now);
    midi_.setLed(d, 16, k.looping || isSet(k.loopIn), now);
    midi_.setLed(d, 17, k.looping, now);
    midi_.setLed(d, 77, k.looping, now);
    midi_.setLed(15, d, loaded, now);
    for (int mode = 0; mode < kPadModes; mode++) midi_.setLed(d, modeNotes[mode], static_cast<int>(view.padMode) == mode, now);
    const int base = padBases[static_cast<int>(view.padMode)];
    if (base < 0) continue;
    for (int p = 0; p < 8; p++) {
      bool on = true;
      if (view.padMode == PadMode::Cue) on = isSet(k.hotCues[static_cast<size_t>(p)]);
      else if (view.padMode == PadMode::Sampler) on = app_.samples[static_cast<size_t>(p)].state == Sample::Ready;
      else if (view.padMode == PadMode::Fx && view.fxHeld >= 0) on = hardwarePad(PadMode::Fx, p) == view.fxHeld;
      midi_.setLed(kPadChannels[d], base + p, on, now);
    }
  }
}

void MidiDeck::fxLedTick(double now) {
  bool active = app_.mix.masterFx.enabled;
  for (const FxUnit& unit : app_.mix.fx) active = active || unit.enabled;
  for (const DeckView& view : app_.view) active = active || view.fxHeld >= 0;
  bool on = false;
  if (active) {
    const int master = app_.mix.master();
    if (master >= 0 && app_.deck(master).playing) {
      const Deck& k = app_.deck(master);
      const double phase = om::grid::beatPhase(k.grid, k.currentTime(), app_.mix.gridOffset);
      on = isSet(phase) && phase < 0.5;
    } else {
      on = static_cast<int>(std::floor(now / 0.25)) % 2 == 0;
    }
  }
  const int status = fxSide_ ? 0x95 : 0x94;
  const int note = fxSlotNote_[static_cast<size_t>(fxSide_)];
  const int address = status * 128 + note;
  const int value = on ? 1 : 0;
  if (address == fxLedAddress_ && value == fxLedValue_ && now - fxLedSentAt_ <= 0.2) return;
  const bool changed = address != fxLedAddress_;
  fxLedAddress_ = address;
  fxLedValue_ = value;
  fxLedSentAt_ = now;
  if (changed) {
    // Only the last address arms the FLX6 zone; it must be sent last.
    for (const int otherStatus : {0x94, 0x95}) {
      for (const int otherNote : {71, 72, 73}) {
        if (otherStatus == status && otherNote == note) continue;
        midi_.sendLedRaw(otherStatus & 15, otherNote, false, now);
      }
    }
  }
  midi_.sendLedRaw(status & 15, note, on, now);
}

}  // namespace omapp
