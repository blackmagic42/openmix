#include "model/mix.h"

#include <cmath>

namespace omapp {

using om::clampv;

namespace {

constexpr double kOpenTimeout = 40;    // s: a file that gives no sign of life; a drive that wakes up takes more than ten
constexpr double kSlowOpen = 2.5;      // s: the DJ is told
constexpr double kStemsTimeout = 30;

Json numberList(const std::vector<double>& v) {
  Json a = Json::array();
  for (double x : v) a.push(Json::number(x));
  return a;
}

// Difference of two phases, by the shortest way.
double phaseError(double target, double actual) {
  double e = target - actual;
  if (e > 0.5) e -= 1;
  if (e < -0.5) e += 1;
  return e;
}

}  // namespace

Mix::Mix(MainQueue& main, Workers& workers) : main_(main), workers_(workers) {
  for (int i = 0; i < kDecks; i++) {
    decks[static_cast<size_t>(i)].mix_ = this;
    decks[static_cast<size_t>(i)].index_ = i;
    decks[static_cast<size_t>(i)].hotCues.fill(kNone);
  }
  for (int u = 0; u < om::kNumFxUnits; u++) {
    fx[static_cast<size_t>(u)].unit = "fx" + std::to_string(u);
    for (int d = 0; d < kDecks; d++) fxAssign[u][d] = u == d;
  }
  masterFx.unit = "master";
}

bool Mix::start(const om::EngineOptions& options, std::function<void()> wake, std::string* err) {
  if (!client.start(options, std::move(wake), err)) return false;
  client.send(Cmd("keylock.precision").flag("on", keylockPrecision));
  client.send(Cmd("master.volume").num("v", masterVolume));
  client.send(Cmd("master.filter").num("v", masterFilter));
  client.send(Cmd("xf.set").num("x", crossfader));
  setSide(0, sides[0]);
  client.send(Cmd("color.type").str("type", om::colorTypeName(colorType)));
  client.send(Cmd("color.enabled").flag("on", colorOn));
  client.send(Cmd("grid.offset").num("sec", gridOffset));
  for (Deck& d : decks) {
    d.send(d.command("deck.volume").num("v", d.volume));
    d.send(d.command("deck.trim").num("v", d.trim));
    d.send(d.command("deck.eq").str("band", "low").num("v", d.eqLow));
    d.send(d.command("deck.eq").str("band", "mid").num("v", d.eqMid));
    d.send(d.command("deck.eq").str("band", "high").num("v", d.eqHigh));
    d.send(d.command("deck.color").num("v", d.color));
    d.send(d.command("deck.pfl").flag("on", d.pfl));
    d.send(d.command("deck.keylock").flag("on", d.keylock));
  }
  // The unit of the master too: its first use must not wait for its memory.
  auto unit = [this](const FxUnit& u) {
    client.send(Cmd("fx.set").str("unit", u.unit).str("type", om::fxTypeName(u.type)).flag("enabled", u.enabled)
                    .num("level", u.level).num("beats", u.beats));
  };
  for (const FxUnit& u : fx) unit(u);
  unit(masterFx);
  updateFxSends();
  client.flush();
  return true;
}

void Mix::stop() {
  client.stop();
  files_.clear();
  opening_.fill(0);
  for (auto& s : stems_) s.reset();
  samples_.fill({});
}

void Mix::update() {
  client.poll([this](const std::string& name, const Json& e) { event(name, e); });
  const double t = now();
  checkDeadlines(t);
  if (!client.refresh()) return;
  const om_state& st = client.state();
  const bool fresh = st.block != seenBlock_;
  if (fresh) {
    seenBlock_ = st.block;
    const double lead = st.t - t;
    if (lead > -0.25 && lead < 1) lead_ = 0.8 * lead_ + 0.2 * std::max(0.0, lead);
  }
  autoMasterIdx = st.sync.auto_master_idx;
  if (masterGate_.open(st.ack, t)) masterIdx = st.sync.master_idx;
  bool ended[kDecks];
  for (size_t i = 0; i < decks.size(); i++) ended[i] = decks[i].adopt(st, t, fresh);
  for (int i = 0; i < kDecks; i++)
    if (ended[i] && onEnded) onEnded(i);
}

void Mix::flush() {
  for (Deck& d : decks) d.sendGrid();
  client.flush();
}

double Mix::leadEstimate() const {
  const om_device_state& dev = client.state().device;
  const double half = dev.sample_rate > 0 && dev.period_frames > 0 ? 0.5 * dev.period_frames / dev.sample_rate : 0.0025;
  return std::max(0.0, lead_) + half;
}

// ---- mixer --------------------------------------------------------------------

void Mix::setMasterVolume(double v) {
  v = clampv(v, 0.0, 1.0);
  if (v == masterVolume) return;
  masterVolume = v;
  client.send(Cmd("master.volume").num("v", v));
}

void Mix::setMasterFilter(double v) {
  v = clampv(v, -1.0, 1.0);
  if (v == masterFilter) return;
  masterFilter = v;
  client.send(Cmd("master.filter").num("v", v));
}

void Mix::setCrossfader(double x) {
  x = clampv(x, 0.0, 1.0);
  if (x == crossfader) return;
  crossfader = x;
  client.send(Cmd("xf.set").num("x", x));
}

void Mix::setSide(int deck, om::XfSide side) {
  sides[static_cast<size_t>(deck)] = side;
  std::string list = "[";
  for (om::XfSide s : sides) list += s == om::XfSide::A ? "\"A\"," : "\"B\",";
  list.back() = ']';
  client.send(Cmd("xf.sides").raw("sides", list));
}

void Mix::setColorType(om::ColorType t) {
  if (t == colorType) return;
  colorType = t;
  client.send(Cmd("color.type").str("type", om::colorTypeName(t)));
}

void Mix::setColorOn(bool on) {
  if (on == colorOn) return;
  colorOn = on;
  client.send(Cmd("color.enabled").flag("on", on));
}

void Mix::setGridOffset(double sec) {
  if (sec == gridOffset) return;
  gridOffset = sec;
  client.send(Cmd("grid.offset").num("sec", sec));
}

void Mix::setKeylockPrecision(bool on) {
  if (on == keylockPrecision) return;
  keylockPrecision = on;
  client.send(Cmd("keylock.precision").flag("on", on));
}

void Mix::setFx(FxUnit& u, om::FxType type) {
  if (type == u.type) return;
  u.type = type;
  client.send(Cmd("fx.set").str("unit", u.unit).str("type", om::fxTypeName(type)));
}

void Mix::setFxOn(FxUnit& u, bool on) {
  if (on == u.enabled) return;
  u.enabled = on;
  client.send(Cmd("fx.set").str("unit", u.unit).flag("enabled", on));
}

void Mix::setFxLevel(FxUnit& u, double level) {
  level = clampv(level, 0.0, 1.0);
  if (level == u.level) return;
  u.level = level;
  client.send(Cmd("fx.set").str("unit", u.unit).num("level", level));
}

void Mix::setFxBeats(FxUnit& u, double beats) {
  if (beats == u.beats) return;
  u.beats = beats;
  client.send(Cmd("fx.set").str("unit", u.unit).num("beats", beats));
}

void Mix::updateFxSends() {
  std::string m = "[";
  for (const auto& row : fxAssign) {
    m += '[';
    for (bool on : row) m += on ? "true," : "false,";
    m.back() = ']';
    m += ',';
  }
  m.back() = ']';
  client.send(Cmd("fx.sends").raw("assign", m));
}

void Mix::setPadFx(int deck, const PadPreset* preset) {
  Cmd c = decks[static_cast<size_t>(deck)].command("fx.pad");
  if (!preset) {
    c.raw("preset", "null");
  } else {
    c.raw("preset", format("{\"type\":\"%s\",\"beats\":%g,\"level\":%g}", om::fxTypeName(preset->type), preset->beats, preset->level));
  }
  client.send(c);
}

// ---- sync -----------------------------------------------------------------------

void Mix::toggleMaster(int deck) {
  masterIdx = masterIdx == deck ? -1 : deck;
  masterGate_.mark(client.send(Cmd("sync.master").numOrNull("deck", masterIdx < 0 ? kNone : masterIdx)), now());
}

int Mix::referenceDeck(int exclude) const {
  if (masterIdx >= 0 && masterIdx != exclude && decks[static_cast<size_t>(masterIdx)].bpm() > 0) return masterIdx;
  if (autoMasterIdx >= 0 && autoMasterIdx != exclude) {
    const Deck& m = decks[static_cast<size_t>(autoMasterIdx)];
    if (m.bpm() > 0 && m.playing) return autoMasterIdx;
  }
  // A deck that follows nobody first: two followers would chase each other.
  for (const bool followers : {false, true}) {
    for (int j = 0; j < kDecks; j++) {
      const Deck& d = decks[static_cast<size_t>(j)];
      if (j != exclude && d.playing && d.bpm() > 0 && (followers || !d.synced)) return j;
    }
  }
  return -1;
}

double syncRatio(const Deck& d, const Deck& m, double gridOffset) {
  const double mBase = m.tempo / (1 + m.pllCorr);
  const double pd = om::grid::localPeriod(d.grid, d.currentTime(), gridOffset);
  const double pm = om::grid::localPeriod(m.grid, m.currentTime(), gridOffset);
  double ratio = pd > 0 && pm > 0 ? mBase * pd / pm : m.bpm() * mBase / d.bpm();
  if (!(ratio > 0) || !std::isfinite(ratio)) return d.tempo;
  while (ratio > om::kTempoMax) ratio /= 2;
  while (ratio < om::kTempoMin) ratio *= 2;
  return ratio;
}

bool Mix::sync(int deck) {
  Deck& d = decks[static_cast<size_t>(deck)];
  const int mi = referenceDeck(deck);
  if (!d.loaded || !(d.bpm() > 0) || mi < 0) return false;
  const Deck& m = decks[static_cast<size_t>(mi)];
  const double t = now();
  const uint32_t seq = d.send(d.command("sync.do"));
  // What the engine is about to do: tempo, then the bars together.
  d.tempo = syncRatio(d, m, gridOffset);
  if (d.playing) d.model_.setRate(t, d.tempo);
  const double pos = d.positionAt(t);
  const double pm = om::grid::barPhase(m.grid, m.positionAt(t), gridOffset);
  const double pd = om::grid::barPhase(d.grid, pos, gridOffset);
  if (isSet(pm) && isSet(pd)) {
    const double err = phaseError(pm, pd);
    double target = d.grid.hasDynamic()
                        ? om::grid::timeAtIndex(d.grid, om::grid::indexFracAt(d.grid, pos, gridOffset) + err * 4, gridOffset)
                        : pos + err * 4 * om::grid::period(d.grid, pos, gridOffset);
    if (std::isfinite(target)) d.jump(clampv(target, -om::kPreRollSec, d.duration), seq);
  }
  d.synced = true;
  d.syncBase = d.syncRef = d.tempo;
  d.pllCorr = 0;
  d.tempoGate_.mark(seq, t);
  d.syncGate_.mark(seq, t);
  d.loopGate_.mark(seq, t);
  d.transport_.mark(seq, t);
  return true;
}

void Mix::snapToRef(int deck, double maxErr) {
  Deck& d = decks[static_cast<size_t>(deck)];
  if (!d.hasGrid()) return;
  const uint32_t seq = d.send(d.command("sync.snap").num("maxErr", maxErr));
  int mi = -1;
  if (masterIdx >= 0 && masterIdx != deck && decks[static_cast<size_t>(masterIdx)].playing &&
      decks[static_cast<size_t>(masterIdx)].hasGrid())
    mi = masterIdx;
  for (int j = 0; j < kDecks && mi < 0; j++)
    if (j != deck && decks[static_cast<size_t>(j)].playing && decks[static_cast<size_t>(j)].hasGrid()) mi = j;
  if (mi < 0) return;
  const double t = now();
  const double pos = d.positionAt(t);
  const double err = phaseError(om::grid::beatPhase(decks[static_cast<size_t>(mi)].grid, decks[static_cast<size_t>(mi)].positionAt(t), gridOffset),
                                om::grid::beatPhase(d.grid, pos, gridOffset));
  if (!(std::fabs(err) <= maxErr)) return;
  d.jump(clampv(pos + err * om::grid::period(d.grid, pos, gridOffset), -om::kPreRollSec, d.duration), seq);
}

void Mix::reanchorSync(int deck) {
  const Deck& d = decks[static_cast<size_t>(deck)];
  if (deck != master() && d.synced && d.playing) client.send(d.command("sync.reanchor"));
}

void Mix::setJogHold(int hand, bool on) {
  const unsigned before = hands_;
  hands_ = on ? hands_ | 1u << hand : hands_ & ~(1u << hand);
  if ((before != 0) != (hands_ != 0)) client.send(Cmd("sync.jogHold").flag("on", hands_ != 0));
}

void Mix::movedByHand(int deck) {
  if (deck != master()) {
    reanchorSync(deck);
    return;
  }
  for (const Deck& d : decks)
    if (d.index() != deck && d.synced && d.playing) client.send(d.command("sync.reanchor").flag("exact", true));
}

// ---- tracks -----------------------------------------------------------------------

bool Mix::readFile(const Json& request, uint32_t loadId) {
  std::string err = "engine";
  if (client.engine() && client.engine()->loadFile(om::json::stringify(request), &err)) return true;
  // Told later: the caller has not finished yet.
  main_.post([this, loadId, err] { fileError(loadId, "unreadable", err); });
  return false;
}

void Mix::abort(uint32_t loadId) { client.send(Cmd("pcm.abort").num("loadId", loadId)); }

uint32_t Mix::load(int deck, LoadRequest request) {
  cancelLoad(deck);
  const uint32_t id = newLoadId();
  Json r = Json::object();
  r.set("loadId", Json::number(id));
  r.set("path", Json::string(request.path));
  r.set("kind", Json::string("track"));
  r.set("bands", Json::boolean(true));
  r.set("tempo", Json::boolean(request.tempo));
  r.set("key", Json::boolean(request.key));
  r.set("range", numberList({request.lo, request.hi}));
  if (!request.imported.empty()) r.set("imported", numberList(request.imported));
  files_[id] = {deck, std::move(request), now() + kOpenTimeout};
  opening_[static_cast<size_t>(deck)] = id;
  readFile(r, id);
  return id;
}

void Mix::cancelLoad(int deck) {
  uint32_t& id = opening_[static_cast<size_t>(deck)];
  if (!id) return;
  abort(id);
  files_.erase(id);
  id = 0;
}

void Mix::unload(int deck) {
  cancelLoad(deck);
  dropStems(deck);
  Deck& d = decks[static_cast<size_t>(deck)];
  if (!d.loaded) return;
  if (const auto it = files_.find(d.loadId); it != files_.end()) {
    if (!it->second.complete) abort(d.loadId);
    files_.erase(it);
  }
  d.clear();
  const uint32_t seq = d.send(d.command("deck.unload"));
  for (Gate* g : {&d.transport_, &d.tempoGate_, &d.loopGate_, &d.syncGate_}) g->mark(seq, now());
}

void Mix::fileOpen(uint32_t loadId, const Json& e) {
  for (size_t slot = 0; slot < samples_.size(); slot++) {
    if (samples_[slot].loadId != loadId) continue;
    client.request(Cmd("sampler.load").num("slot", static_cast<double>(slot)).num("loadId", loadId), [this, slot, loadId](const Json& r) {
      SampleLoad& s = samples_[slot];
      if (s.loadId != loadId) return;
      s.loadId = 0;
      if (const auto done = std::move(s.done)) done(r["ok"].asBool() ? "" : r["error"].asString());
    });
    return;
  }
  const auto it = files_.find(loadId);
  if (it == files_.end() || it->second.opened) return;
  Load& l = it->second;
  Deck& d = decks[static_cast<size_t>(l.deck)];
  // The track it replaces: nothing more to read for it.
  dropStems(l.deck);
  if (const auto old = files_.find(d.loadId); d.loaded && old != files_.end()) {
    if (!old->second.complete) abort(d.loadId);
    if (!old->second.complete || old->second.analysed) files_.erase(old);  // else its analysis is still wanted
  }
  l.opened = true;
  opening_[static_cast<size_t>(l.deck)] = 0;
  const double rate = e["sampleRate"].asNumber(0);
  d.attach(loadId, rate > 0 ? e["frames"].asNumber(0) / rate : 0, l.request.grid);
  Json g = Json::object();
  g.set("bpm", Json::number(d.grid.bpm));
  g.set("beatOffset", isSet(d.grid.beatOffset) ? Json::number(d.grid.beatOffset) : Json::null());
  g.set("beats", d.grid.beats.empty() ? Json::null() : numberList(d.grid.beats));
  g.set("gridShift", Json::number(d.grid.gridShift));
  g.set("barAnchor", Json::number(d.grid.barAnchor));
  const uint32_t seq = client.request(d.command("deck.load").num("loadId", loadId).raw("grid", om::json::stringify(g)),
                                      [this, loadId](const Json& r) {
                                        if (!r["ok"].asBool()) fileError(loadId, "refused", r["error"].asString());
                                      });
  for (Gate* gate : {&d.transport_, &d.tempoGate_, &d.loopGate_, &d.syncGate_}) gate->mark(seq, now());
  if (const auto opened = l.request.opened) opened();
}

void Mix::fileWave(uint32_t loadId) {
  const auto it = files_.find(loadId);
  if (it == files_.end() || !client.engine()) return;
  struct Arrays {
    om::TrackArrayData fineTop, fineBottom, low, mid, high;
  };
  auto a = std::make_shared<Arrays>();
  om::Engine& e = *client.engine();
  const bool ok = e.takeTrackArray(loadId, om::TrackArray::FineTop, a->fineTop) &&
                  e.takeTrackArray(loadId, om::TrackArray::FineBottom, a->fineBottom) &&
                  e.takeTrackArray(loadId, om::TrackArray::Low, a->low) &&
                  e.takeTrackArray(loadId, om::TrackArray::Mid, a->mid) &&
                  e.takeTrackArray(loadId, om::TrackArray::High, a->high);
  // Kept for nobody: the engine gives the memory back.
  om::TrackArrayData unused;
  e.takeTrackArray(loadId, om::TrackArray::Top, unused);
  e.takeTrackArray(loadId, om::TrackArray::Bottom, unused);
  if (!ok) return;
  const int deck = it->second.deck;
  const double duration = decks[static_cast<size_t>(deck)].duration;
  workers_.run(
      [a, duration, prepare = prepareWave] {
        const size_t fine = std::min(a->fineTop.s8.size(), a->fineBottom.s8.size());
        const size_t bands = std::min({a->low.f32.size(), a->mid.f32.size(), a->high.f32.size()});
        std::shared_ptr<const WaveData> w = buildWave(a->fineTop.s8.data(), a->fineBottom.s8.data(), fine, 4000, a->low.f32.data(),
                                                      a->mid.f32.data(), a->high.f32.data(), bands, 400, duration);
        if (w && prepare) prepare(w);
        return w;
      },
      [this, loadId, deck](std::shared_ptr<const WaveData> w) {
        Deck& d = decks[static_cast<size_t>(deck)];
        if (d.loadId != loadId) return;
        d.wave = std::move(w);
        const auto found = files_.find(loadId);
        if (found != files_.end() && found->second.request.waveReady) found->second.request.waveReady();
      });
}

void Mix::fileError(uint32_t loadId, const std::string& error, const std::string& message) {
  for (auto& s : stems_) {
    if (!s || (s->ids[0] != loadId && s->ids[1] != loadId && s->ids[2] != loadId)) continue;
    const auto failed = std::move(s->request.failed);
    dropStems(s->deck);
    if (failed) failed(message.empty() ? error : message);
    return;
  }
  for (SampleLoad& s : samples_) {
    if (s.loadId != loadId) continue;
    s.loadId = 0;
    if (const auto done = std::move(s.done)) done(message.empty() ? error : message);
    return;
  }
  const auto it = files_.find(loadId);
  if (it == files_.end()) return;
  const Load l = std::move(it->second);
  files_.erase(it);
  if (opening_[static_cast<size_t>(l.deck)] == loadId) opening_[static_cast<size_t>(l.deck)] = 0;
  if (error == "refused" && decks[static_cast<size_t>(l.deck)].loadId == loadId) unload(l.deck);
  if (l.request.failed) l.request.failed(error, message);
}

void Mix::checkDeadlines(double t) {
  std::vector<uint32_t> late;
  std::function<void()> tell;
  for (auto& [id, l] : files_) {
    if (l.opened) continue;
    if (t > l.deadline) late.push_back(id);
    else if (!l.slow && t > l.deadline - kOpenTimeout + kSlowOpen) l.slow = true, tell = l.request.slow;
  }
  if (tell) tell();
  for (const auto& s : stems_)
    if (s && t > s->deadline) late.push_back(s->ids[0]);
  for (const SampleLoad& s : samples_)
    if (s.loadId && t > s.deadline) late.push_back(s.loadId);
  for (uint32_t id : late) {
    abort(id);
    fileError(id, "timeout", "");
  }
}

void Mix::event(const std::string& name, const Json& e) {
  const auto id = static_cast<uint32_t>(e["loadId"].asNumber(0));
  if (name == "file.open") return fileOpen(id, e);
  if (name == "file.wave") return fileWave(id);
  if (name == "pcm.error") return fileError(id, e["error"].asString(), e["message"].asString());
  if (name == "pcm.done") {
    if (const auto it = files_.find(id); it != files_.end()) it->second.complete = true;
    for (auto& s : stems_)
      if (s && (s->ids[0] == id || s->ids[1] == id || s->ids[2] == id)) return stemDone(*s, id);
    return;
  }
  if (name == "file.done") {
    const auto it = files_.find(id);
    if (it == files_.end()) return;
    // Its picture may still be on a worker: only the analysis is over.
    const auto analysed = std::move(it->second.request.analysed);
    it->second.analysed = true;
    if (decks[static_cast<size_t>(it->second.deck)].loadId != id) files_.erase(it);
    if (analysed) analysed(e);
    return;
  }
  if (onEvent) onEvent(name, e);
}

// ---- stems --------------------------------------------------------------------------

void Mix::loadStems(int deck, StemsRequest request) {
  dropStems(deck);
  const Deck& d = decks[static_cast<size_t>(deck)];
  if (!d.loaded) return;
  auto s = std::make_unique<StemsLoad>();
  s->deck = deck;
  s->track = d.loadId;
  s->deadline = now() + kStemsTimeout;
  Json r = Json::object();
  Json ids = Json::array(), paths = Json::array();
  for (uint32_t& id : s->ids) {
    id = newLoadId();
    ids.push(Json::number(id));
  }
  for (const std::string& p : request.paths) paths.push(Json::string(p));
  s->request = std::move(request);
  r.set("kind", Json::string("stems"));
  r.set("loadIds", std::move(ids));
  r.set("paths", std::move(paths));
  r.set("track", Json::number(d.loadId));
  r.set("lag", Json::null());
  const uint32_t first = s->ids[0];
  stems_[static_cast<size_t>(deck)] = std::move(s);
  readFile(r, first);
}

void Mix::stemDone(StemsLoad& s, uint32_t loadId) {
  size_t done = 0;
  for (size_t k = 0; k < 3; k++) {
    if (s.ids[k] == loadId) s.done[k] = true;
    done += s.done[k];
  }
  if (done < 3) return;
  const int deck = s.deck;
  const uint32_t track = s.track;
  const auto ids = s.ids;
  const auto ready = std::move(s.request.ready);
  const auto failed = std::move(s.request.failed);
  stems_[static_cast<size_t>(deck)].reset();
  const Deck& d = decks[static_cast<size_t>(deck)];
  if (d.loadId != track) return;
  client.request(d.command("deck.stems").num("vocals", ids[0]).num("drums", ids[1]).num("bass", ids[2]),
                 [this, deck, track, ready, failed](const Json& r) {
                   Deck& on = decks[static_cast<size_t>(deck)];
                   if (on.loadId != track) return;
                   if (!r["ok"].asBool()) {
                     if (failed) failed(r["error"].asString());
                     return;
                   }
                   on.stemsReady = true;
                   if (ready) ready();
                 });
}

void Mix::dropStems(int deck) {
  auto& s = stems_[static_cast<size_t>(deck)];
  if (!s) return;
  for (uint32_t id : s->ids) abort(id);
  s.reset();
}

// ---- samples ---------------------------------------------------------------------------

void Mix::loadSample(int slot, const std::string& path, std::function<void(const std::string& error)> done) {
  SampleLoad& s = samples_[static_cast<size_t>(slot)];
  if (s.loadId) abort(s.loadId);
  s = {newLoadId(), now() + kOpenTimeout, std::move(done)};
  Json r = Json::object();
  r.set("loadId", Json::number(s.loadId));
  r.set("path", Json::string(path));
  r.set("kind", Json::string("sample"));
  r.set("bands", Json::boolean(false));
  r.set("tempo", Json::boolean(false));
  r.set("key", Json::boolean(false));
  readFile(r, s.loadId);
}

void Mix::clearSample(int slot) {
  SampleLoad& s = samples_[static_cast<size_t>(slot)];
  if (s.loadId) abort(s.loadId);
  s = {};
  client.send(Cmd("sampler.clear").num("slot", slot));
}

uint32_t Mix::playSample(int slot, double gain) {
  nextVoice_ = nextVoice_ % 0x7ffffffe + 1;
  client.send(Cmd("sampler.play").num("slot", slot).num("voice", nextVoice_).num("gain", gain));
  return nextVoice_;
}

void Mix::stopSample(uint32_t voice) { client.send(Cmd("sampler.stop").num("voice", voice)); }

}  // namespace omapp
