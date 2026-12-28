// The Studio: the project and its undo, the transport, the keys, the toolbar
// and the layout (owner: app). Rack, instrument, browser and help are in
// editor_panels.cpp, the waveform under the decks in editor_lane.cpp.
// Port of src/js/studio/studio.js.
#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include "studio/editor_state.h"
#include "sys/sys.h"

namespace omapp::studio {

namespace {

constexpr float kToolbar = 44, kHead = 30, kBrowser = 216, kInstrument = 356;
constexpr size_t kUndoSteps = 200, kUndoNotes = 2'000'000;
constexpr std::array<std::string_view, 10> kSounds{"mp3", "wav", "ogg", "flac", "m4a", "aac", "aif", "aiff", "opus", "webm"};

struct ToolKey {
  Tool tool;
  Icon icon;
  int key;
  std::string_view text;
};
constexpr std::array<ToolKey, 6> kTools{{{Tool::Draw, Icon::Pencil, 'P', "studio_tool_draw"},
                                         {Tool::Paint, Icon::Brush, 'B', "studio_tool_paint"},
                                         {Tool::Slice, Icon::Scissors, 'C', "studio_tool_slice"},
                                         {Tool::Delete, Icon::Eraser, 'D', "studio_tool_delete"},
                                         {Tool::Select, Icon::Select, 'E', "studio_tool_select"},
                                         {Tool::Mute, Icon::Mute, 'T', "studio_tool_mute"}}};

// A button of the mouse went down in r, and on nothing that is above it.
bool pressedIn(const Ui& u, const Rect& r) {
  const Event* e = u.pending();
  return e && e->type == Event::Press && !u.menuOpen() && !u.dialogOpen() && r.contains(u.mx, u.my);
}

// The magnet of an editor and the list of what it holds to.
struct Hold {
  int ticks;
  std::string text;
};
std::vector<std::string> textsOf(const std::vector<Hold>& holds) {
  std::vector<std::string> all;
  for (const Hold& h : holds) all.push_back(h.text);
  return all;
}
float magnetWidth(Ui& u, const std::vector<Hold>& holds) { return 14 + 5 + pickWidth(u, textsOf(holds)); }
void magnet(Ui& u, std::string_view id, Rect line, const std::vector<Hold>& holds, int snap, int usual, std::function<void(int)> chosen) {
  icon(u.d, line.cutLeft(14, 5), Icon::Magnet, 14, color::kDim);
  int on = -1, def = -1;
  for (size_t i = 0; i < holds.size(); i++) {
    if (holds[i].ticks == snap) on = static_cast<int>(i);
    if (holds[i].ticks == usual) def = static_cast<int>(i);
  }
  pick(u, makeId(id), line.centered(line.w, 24), textsOf(holds), on < 0 ? def : on,
       [holds, chosen = std::move(chosen)](int i) { chosen(holds[static_cast<size_t>(i)].ticks); }, tr("studio_snap_title"));
}

// The display of the transport: where it plays, its tempo, and who gives it. Its width never moves.
struct Lcd {
  Font place = display(15, 700, 0.45f), unit = ui(8.5f, 700, 0.68f), chip = ui(9, 800, 0.54f);
  std::string free = upper(tr("studio_free"));
  float placeWidth, unitWidth, chipWidth;
  explicit Lcd(Ui& u) {
    placeWidth = std::max(62.0f, std::ceil(u.d.width("100.4.4", place)));
    unitWidth = std::ceil(u.d.width("BPM", unit)) + 1;
    chipWidth = std::ceil(std::max(u.d.width("MASTER 100.0", chip), u.d.width(free, chip))) + 12;
  }
  float width() const { return 11 + placeWidth + 6 + 46 + 6 + unitWidth + 6 + chipWidth + 9; }
};

}  // namespace

std::string shortName(std::string_view text) {
  const auto blank = [](char c) { return c == ' ' || c == '\t'; };
  while (!text.empty() && blank(text.front())) text.remove_prefix(1);
  size_t end = 0;
  for (size_t characters = 0; end < text.size() && characters < kLongestName; characters++) {
    end++;
    while (end < text.size() && (static_cast<uint8_t>(text[end]) & 0xc0) == 0x80) end++;
  }
  text = text.substr(0, end);
  while (!text.empty() && blank(text.back())) text.remove_suffix(1);
  return std::string(text);
}

std::string percent(double v) { return std::to_string(std::lround(v * 100)) + " %"; }

std::string withKey(std::string_view text, std::string_view key) { return std::string(tr(text)) + " (" + std::string(key) + ")"; }

// ---- the project and its undo -------------------------------------------------------

Editor::State::State(Project initial, App* owner) : app(owner) {
  desk.project = initial.channels.empty() || initial.patterns.empty() ? defaultProject() : std::move(initial);
  if (app) audio = std::make_shared<EditorAudio>(*app);
  desk.changed = [this] { commit(); };
  desk.undo = [this] { restore(false); };
  desk.redo = [this] { restore(true); };
  desk.locate = [this](int at) { locate(at); };
  desk.audition = [this](int pitch, int velocity, double seconds) {
    if (audio) audio->audition(desk.channel, pitch, velocity, seconds);
  };
  arrangement.openPattern = [this](const std::string& id) {
    const auto& all = desk.project.patterns;
    const auto found = std::find_if(all.begin(), all.end(), [&](const Pattern& p) { return p.id == id; });
    if (found == all.end()) return;
    choosePattern(static_cast<size_t>(found - all.begin()));
    show(Page::Piano);
  };
  rebuild();
  history.push_back(desk.project);
}

void Editor::State::rebuild() {
  Project& p = desk.project;
  desk.channel = std::min(desk.channel, p.channels.size() - 1);
  p.current = std::min(p.current, p.patterns.size() - 1);
  bar = std::clamp(bar, 0, p.pattern().bars - 1);
  flat = p.songMode ? flattenSong(p) : flattenPattern(p, p.pattern());
  longest = 0;
  for (const FlatNote& n : flat.notes) longest = std::max(longest, n.length);
  stale = false;
  if (tick >= flat.length) tick = flat.loopStart;
  position();
  if (audio) audio->sync(p, flat);
}

void Editor::State::mark() {
  dirty = true;
  if (app) saveAt = app->now() + 0.45;
}

void Editor::State::live() {
  stale = true;
  mark();
}

void Editor::State::apply(Turn t) {
  if (t == Turn::Moving) live();
  if (t == Turn::Done) commit();
}

void Editor::State::save() {
  if (app && dirty) app->settings.set("studioProject", toJson(desk.project));
  dirty = false;
}

void Editor::State::commit() {
  rebuild();
  history.erase(history.begin() + static_cast<std::ptrdiff_t>(cursor) + 1, history.end());
  history.push_back(desk.project);
  // The last steps, within what the memory may hold.
  size_t kept = 0, notes = 0;
  for (auto step = history.rbegin(); step != history.rend() && kept < kUndoSteps; ++step, kept++) {
    for (const Pattern& p : step->patterns) notes += p.notes.size();
    if (kept >= 2 && notes > kUndoNotes) break;
  }
  history.erase(history.begin(), history.end() - static_cast<std::ptrdiff_t>(kept));
  cursor = history.size() - 1;
  mark();
}

void Editor::State::restore(bool forward) {
  if (forward ? cursor + 1 >= history.size() : cursor == 0) return;
  cursor = forward ? cursor + 1 : cursor - 1;
  arrangement.reset();
  stroke = {};
  grip = {};
  naming = {};
  desk.project = history[cursor];
  rebuild();
  mark();
}

std::function<void(int)> Editor::State::later(std::function<void(State&, int)> run) {
  return [weak = weak_from_this(), run = std::move(run)](int chosen) {
    if (const auto self = weak.lock()) run(*self, chosen);
  };
}

std::function<void(int)> Editor::State::onChannel(std::function<bool(State&, Channel&, int)> run) {
  return later([id = desk.project.channels[desk.channel].id, run = std::move(run)](State& s, int chosen) {
    auto& all = s.desk.project.channels;
    const auto found = std::find_if(all.begin(), all.end(), [&](const Channel& c) { return c.id == id; });
    if (found != all.end() && run(s, *found, chosen)) s.commit();
  });
}

void Editor::State::flash(const std::string& text) {
  if (app) app->flash(text);
}

void Editor::State::select(size_t channel) {
  if (channel == desk.channel) return;
  desk.channel = std::min(channel, desk.project.channels.size() - 1);
  panelScroll = {};
}

void Editor::State::show(Page p) {
  page = p;
  if (p != Page::Rack) onSong = false;
}

void Editor::State::choosePattern(size_t index) {
  if (index >= desk.project.patterns.size()) return;
  bar = 0;
  if (index == desk.project.current) return;
  desk.project.current = index;
  commit();
}

void Editor::State::addPattern(bool copy) {
  Project& p = desk.project;
  if (p.patterns.size() >= kMaxPatterns) return;
  Pattern fresh;
  if (copy) fresh = p.pattern();
  fresh.id = newId();
  fresh.name = copy ? shortName(p.pattern().name + " 2") : "Pattern " + std::to_string(p.patterns.size() + 1);
  fresh.bars = p.pattern().bars;
  p.patterns.push_back(std::move(fresh));
  choosePattern(p.patterns.size() - 1);
}

void Editor::State::dropPattern() {
  Project& p = desk.project;
  if (p.patterns.size() < 2) return;
  arrangement.reset();
  removePattern(p, p.current);
  bar = 0;
  commit();
}

void Editor::State::setBars(int bars) {
  Pattern& pattern = desk.project.pattern();
  bars = std::clamp(bars, 1, kMaxBars);
  if (bars == pattern.bars) return;
  pattern.bars = bars;
  commit();
}

uint32_t Editor::State::nextColor() const { return kChannelColors[desk.project.channels.size() % kChannelColors.size()]; }

void Editor::State::addChannel(Channel channel) {
  auto& all = desk.project.channels;
  if (all.size() >= kMaxChannels) {
    flash(tr("studio_channels_full", {{"n", kMaxChannels}}));
    return;
  }
  all.push_back(std::move(channel));
  select(all.size() - 1);
  commit();
  desk.audition(60, 89, 0.3);
}

void Editor::State::dropChannel(size_t index) {
  Project& p = desk.project;
  if (p.channels.size() < 2 || index >= p.channels.size()) return;
  removeChannel(p, index);
  if (index < desk.channel) desk.channel--;  // the same one stays on the table
  commit();
}

void Editor::State::importFiles(const std::vector<std::string>& paths) {
  auto& all = desk.project.channels;
  size_t sounds = 0, added = 0;
  for (const std::string& path : paths) {
    if (std::find(kSounds.begin(), kSounds.end(), sys::extension(path)) == kSounds.end()) continue;
    sounds++;
    if (all.size() >= kMaxChannels) continue;
    all.push_back(sampleChannel("file:" + path, shortName(sys::withoutExtension(sys::fileName(path))), nextColor()));
    added++;
  }
  if (!sounds) flash(std::string(tr("studio_drop_none")));
  if (added < sounds) flash(tr("studio_channels_full", {{"n", kMaxChannels}}));
  if (!added) return;
  select(all.size() - 1);
  show(Page::Sample);
  commit();
}

void Editor::State::askFiles() {
  if (!app) return;
  sys::FileFilter filter{"Audio", ""};
  for (const std::string_view type : kSounds) filter.patterns += (filter.patterns.empty() ? "*." : ";*.") + std::string(type);
  app->pickFiles("Studio", filter, true, [weak = weak_from_this()](const std::vector<std::string>& files) {
    if (const auto self = weak.lock(); self && !files.empty()) self->importFiles(files);
  });
}

const SampleEditor::Source& Editor::State::source(size_t channel) const {
  static const SampleEditor::Source none;
  return audio ? audio->source(channel) : none;
}

// ---- the transport ------------------------------------------------------------------

// Where the playheads of the two canvases are.
void Editor::State::position() {
  desk.songTick = desk.patternTick = -1;
  if (!running) return;
  const Project& p = desk.project;
  const double length = p.pattern().length();
  if (!p.songMode) {
    desk.patternTick = std::fmod(tick + length - p.loopOffset * kBeat, length);
    return;
  }
  desk.songTick = tick;
  const auto& tracks = p.song.tracks;
  const bool alone = std::any_of(tracks.begin(), tracks.end(), [](const SongTrack& t) { return t.solo; });
  for (const Clip& c : p.song.clips) {
    const SongTrack& t = tracks[static_cast<size_t>(c.track)];
    if (c.mute || c.pattern != p.pattern().id || t.mute || (alone && !t.solo) || tick < c.start || tick >= c.start + c.length) continue;
    desk.patternTick = std::fmod(tick - c.start, length);
    return;
  }
}

double Editor::State::bpmNow() const {
  const double master = app && following ? app->masterBpm() : 0;
  return master > 0 ? master : desk.project.bpm;
}

void Editor::State::locate(int at) {
  tick = std::clamp(at, 0, std::max(0, flat.length - 1));
  if (audio) pending = audio->locate(static_cast<int>(tick));
  position();
}

void Editor::State::play(bool on) {
  if (audio && !app->mix.client.engine()) {
    flash(std::string(tr("seq_native_only")));
    return;
  }
  if (on && !running) {
    rebuild();
    locate(flat.loopStart);
  }
  running = on;
  if (audio) pending = audio->play(on);
  position();
}

void Editor::State::stop() {
  if (running) play(false);
  locate(flat.loopStart);
}

void Editor::State::mode(bool song) {
  if (desk.project.songMode == song) return;
  desk.project.songMode = song;
  commit();
  if (running) locate(flat.loopStart);
}

void Editor::State::opened() { onSong = true; }

void Editor::State::update(double shown) {
  if (stale) rebuild();
  if (audio) {
    audio->update(desk.project, flat);
    if (dirty && app->now() >= saveAt) save();
    const auto& st = app->mix.state();
    if (!st.block || (pending && static_cast<int32_t>(st.ack - pending) < 0)) return;
    pending = 0;
    running = st.seq.playing != 0;
    following = st.seq.following != 0;
    tick = st.seq.beat * kBeat;
    if (running) tick += std::clamp(shown - st.t, -0.2, 0.2) * bpmNow() * kBeat / 60;
  } else if (running && lastShown >= 0) {
    tick += std::max(0.0, shown - lastShown) * desk.project.bpm * kBeat / 60;
  }
  lastShown = shown;
  const int span = flat.loopEnd - flat.loopStart;
  if (span > 0 && tick >= flat.loopEnd) tick = flat.loopStart + std::fmod(tick - flat.loopStart, span);
  tick = std::max(0.0, tick);
  position();
}

// ---- the keys -----------------------------------------------------------------------

void Editor::State::keyboard(Ui& u) {
  const Event* e = u.pending();
  if (!e || e->type != Event::KeyDown || u.focus() || u.menuOpen() || u.dialogOpen() || u.alt) return;
  const int k = e->key;
  if (u.ctrl) {
    if (k == 'S') {
      save();
      flash(std::string(tr("studio_saved")));
    } else if (k == 'Z' || k == 'Y') {
      if (!u.busy()) restore(k == 'Y' || u.shift);
    } else {
      return;
    }
    u.use();
    return;
  }
  // Nothing changes under a gesture; the transport is always there.
  if (u.busy() && k != key::Space && k != key::Home) {
    u.use();
    return;
  }
  const size_t current = desk.project.current;
  switch (k) {
    case key::Space:
      if (!e->repeat) play(!running);
      break;
    case key::Home: stop(); break;
    case key::Tab: show(page == Page::Rack ? Page::Piano : page == Page::Piano ? Page::Sample : Page::Rack); break;
    case key::F1: showHelp(u); break;
    case key::F4: addPattern(false); break;
    case key::F5: onSong = true; break;
    case key::F6: show(Page::Rack); break;
    case key::F7: show(Page::Piano); break;
    case key::F8: browser = !browser; break;
    case key::F9: show(Page::Sample); break;
    case key::Plus:
    case '=': choosePattern(current + 1); break;
    case key::Minus:
      if (current > 0) choosePattern(current - 1);
      break;
    case 'L': mode(!desk.project.songMode); break;
    default: {
      const auto tool = std::find_if(kTools.begin(), kTools.end(), [&](const ToolKey& t) { return t.key == k; });
      if (tool == kTools.end()) return;
      desk.tool = tool->tool;
    }
  }
  u.use();
}

// ---- the picture --------------------------------------------------------------------

void Editor::State::at(std::string_view name, const Rect& r, int a, int b) {
  if (!app) places[std::string(name) + '/' + std::to_string(a) + '/' + std::to_string(b)] = r;
}

void Editor::State::draw(Ui& u, Rect r, bool keys) {
  if (!app) places.clear();
  if (keys) keyboard(u);
  u.d.pushClip(r);
  u.d.box(r, color::kBack);
  toolbar(u, r.cutTop(kToolbar));
  if (browser) browse(u, r.cutLeft(kBrowser));
  const Rect under = r.cutBottom(std::round(std::clamp(r.h * 0.44f, 250.0f, 400.0f)));
  if (pressedIn(u, r)) onSong = true;
  if (pressedIn(u, under)) onSong = false;
  const bool mine = keys && !u.focus() && !u.menuOpen() && !u.dialogOpen();
  song(u, r, mine && (onSong || page == Page::Rack));
  dock(u, under, mine && !onSong);
  u.d.popClip();
}

void Editor::State::toolbar(Ui& u, Rect r) {
  DrawList& d = u.d;
  d.box(r, rgb(0x171a20), rgb(0x121419), {}, 0, 0);
  d.box(r.cutBottom(1), rgb(0x000000));
  d.box({r.x, r.bottom() - 1, r.w, 1}, color::kLine);
  Rect line = r.inset(10, 0);

  // From the right edge.
  const auto last = [&](std::string_view id, Icon i, const std::string& tip, bool on = false, bool idle = false) {
    PushStyle s;
    if (idle) s.text = color::kFaint;
    return push(u, makeId(id), line.cutRight(26, 3).centered(26, 24), i, {}, on, tip, s);
  };
  if (last("studio-close", Icon::Close, std::string(tr("close"))) && app) app->openStudio(false);
  line.cutRight(9);
  if (last("studio-help", Icon::Keyboard, withKey("studio_help", "F1"), help && u.dialogOpen(help))) showHelp(u);
  if (last("studio-browser", Icon::Browser, withKey("studio_view_browser", "F8"), browser)) browser = !browser;
  line.cutRight(9);
  if (last("studio-redo", Icon::Redo, std::string(tr("studio_redo")), false, cursor + 1 >= history.size())) restore(true);
  if (last("studio-undo", Icon::Undo, std::string(tr("studio_undo")), false, cursor == 0)) restore(false);
  line.cutRight(9);

  // From the left. The highest ranks give way when the window is narrow.
  struct Part {
    int rank;
    float w, h;
    std::function<void(Rect)> draw;
  };
  PushStyle green;
  green.on = color::kPlay;
  green.onText = rgb(0x06140c);
  const std::vector<Segment> modes{{Icon::Pattern, "PAT", std::string(tr("studio_mode_pattern"))},
                                   {Icon::Song, "SONG", std::string(tr("studio_mode_song"))}};
  std::vector<Segment> tools;
  int inHand = -1;
  for (const ToolKey& t : kTools) {
    if (t.tool == desk.tool) inHand = static_cast<int>(tools.size());
    tools.push_back({t.icon, {}, withKey(t.text, std::string(1, static_cast<char>(t.key)))});
  }
  const std::vector<Hold> holds{{kBar, "1"},  {kBeat, "1/4"}, {48, "1/8"},   {kStep, "1/16"},
                                {12, "1/32"}, {32, "1/8T"},   {16, "1/16T"}, {1, std::string(tr("studio_snap_off"))}};
  const std::vector<Part> parts{
      {0, 55, 24,
       [&](Rect b) {
         const Rect start = b.cutLeft(26, 3);
         at("play", start);
         at("stop", b);
         if (push(u, makeId("studio-play"), start, running ? Icon::Stop : Icon::Play, {}, running, tr("studio_play"), green)) play(!running);
         if (push(u, makeId("studio-stop"), b, Icon::Stop, {}, false, tr("studio_stop"))) stop();
       }},
      {2, segmentsWidth(u, modes), 24,
       [&](Rect b) {
         at("mode", b);
         if (const int used = segments(u, makeId("studio-mode"), b, modes, desk.project.songMode ? 1 : 0); used >= 0) mode(used == 1);
       }},
      {1, Lcd(u).width(), 30, [&](Rect b) { lcd(u, b); }},
      {4, segmentsWidth(u, tools), 24,
       [&](Rect b) {
         at("tools", b);
         if (const int used = segments(u, makeId("studio-tool"), b, tools, inHand); used >= 0) desk.tool = kTools[static_cast<size_t>(used)].tool;
       }},
      {5, magnetWidth(u, holds), 24,
       [&](Rect b) {
         magnet(u, "studio-snap", b, holds, desk.project.snap, kStep, later([](State& s, int ticks) {
                  s.desk.project.snap = ticks;
                  s.commit();
                }));
       }},
      {3, 132 + 3 * 29, 24,
       [&](Rect b) {
         std::vector<std::string> names;
         for (const Pattern& p : desk.project.patterns) names.push_back(p.name);
         pick(u, makeId("studio-pattern"), b.cutLeft(132, 3), names, static_cast<int>(desk.project.current),
              later([](State& s, int i) { s.choosePattern(static_cast<size_t>(i)); }), tr("studio_pattern"));
         const auto next = [&](std::string_view id, Icon i, std::string_view tip) {
           const Rect box = b.cutLeft(26, 3);
           at(id, box);
           return push(u, makeId(id), box, i, {}, false, tip);
         };
         if (next("pattern-new", Icon::Plus, withKey("studio_pattern_new", "F4"))) addPattern(false);
         if (next("pattern-copy", Icon::Copy, tr("studio_pattern_clone"))) addPattern(true);
         if (next("pattern-delete", Icon::Trash, tr("studio_pattern_delete"))) dropPattern();
       }},
      {6, dialWidth(u, tr("seq_swing"), 24), 37,
       [&](Rect b) {
         DialStyle s;
         s.max = 0.6;
         s.size = 24;
         s.label = tr("seq_swing");
         s.text = percent;
         apply(dial(u, grip, makeId("studio-swing"), b, desk.project.swing, s));
       }},
  };
  int ranks = static_cast<int>(parts.size());
  const auto width = [&] {
    float w = 0;
    for (const Part& p : parts) w += p.rank < ranks ? p.w + 12 : 0;
    return w;
  };
  while (ranks > 1 && width() > line.w) ranks--;
  for (const Part& p : parts) {
    if (p.rank < ranks) p.draw(line.cutLeft(p.w, 12).centered(p.w, p.h));
  }
  if (audio && !app->mix.client.engine()) d.text(line, tr("seq_native_only"), ui(11), color::kWarn);
}

void Editor::State::lcd(Ui& u, Rect r) {
  DrawList& d = u.d;
  const Lcd l(u);
  d.box(r, color::kInset, color::kLine2, 3);
  d.shadow(r, rgba(0x000000, 0.7f), 3, 0, 1, 0, 3, true);
  r.cutLeft(11);
  const int heard = running ? static_cast<int>(tick) : 0;
  const Rect place = r.cutLeft(l.placeWidth, 6);
  d.text(place, format("%d.%d.%d", heard / kBar + 1, heard % kBar / kBeat + 1, heard % kBeat / kStep + 1), l.place, rgb(0xeaf6ff));
  u.tip(u.hit(makeId("studio-position"), place), tr("studio_position"));

  const Id tempo = makeId("studio-bpm");
  Rect value = r.cutLeft(46, 6).centered(46, 22);
  const Rect unit = r.cutLeft(l.unitWidth, 6);
  if (grip.typing == tempo) value.w = unit.right() - value.x;
  else d.text(unit, "BPM", l.unit, color::kFaint);
  NumberStyle s;
  s.min = 40;
  s.max = 300;
  s.step = 0.5;
  s.decimals = 1;
  at("bpm", value);
  apply(number(u, grip, tempo, value, desk.project.bpm, s, tr("seq_tempo_title")));

  const std::string bpm = fixed(bpmNow(), 1);
  const Rect chip = r.cutLeft(l.chipWidth).centered(l.chipWidth, 17);
  d.box(chip, following ? color::kPlay : rgba(0xffffff, 0.06f), 2);
  d.text(chip, following ? "MASTER " + bpm : l.free, l.chip, following ? rgb(0x06140c) : color::kDim, Align::Center, false);
  const Hit h = u.hit(makeId("studio-follow"), chip);
  if (h.hover) u.tip(h, tr(following ? "seq_status_follow" : "seq_status_free", {{"bpm", bpm}}));
}

void Editor::State::song(Ui& u, Rect r, bool keys) {
  Rect head = paneHead(u, r.cutTop(kHead));
  panelTitle(u, head, Icon::Timeline, tr("studio_arrangement"));
  const auto bars = [](int n) { return tr("studio_bars_n", {{"n", n}}); };
  const std::vector<Hold> holds{{4 * kBar, bars(4)}, {kBar, bars(1)}, {kBeat, "1/4"}, {kStep, "1/16"}, {1, std::string(tr("studio_snap_off"))}};
  magnet(u, "studio-song-snap", head.cutLeft(magnetWidth(u, holds), 10), holds, desk.project.song.snap, kBar, later([](State& s, int ticks) {
           s.desk.project.song.snap = ticks;
           s.commit();
         }));
  u.d.text(head, tr("studio_arr_hint"), ui(10), color::kFaint, Align::Right);
  arrangement.draw(u, r, desk, keys);
  if (keys) u.d.outline(r, fade(color::kGlow, 0.45f));
}

void Editor::State::dock(Ui& u, Rect r, bool keys) {
  DrawList& d = u.d;
  d.box(r.cutTop(1), rgb(0x000000));
  Rect head = paneHead(u, r.cutTop(kHead));
  const std::vector<Segment> pages{{Icon::Rack, std::string(tr("studio_channels")), withKey("studio_channels", "F6")},
                                   {Icon::Piano, std::string(tr("studio_pianoroll")), withKey("studio_pianoroll", "F7")},
                                   {Icon::Wave, std::string(tr("studio_sample")), withKey("studio_sample", "F9")}};
  const float tabs = segmentsWidth(u, pages);
  const int used = segments(u, makeId("studio-page"), head.cutLeft(tabs, 14).centered(tabs, 24), pages, static_cast<int>(page));
  if (used >= 0) show(static_cast<Page>(used));

  if (page == Page::Rack) {
    const int count = desk.project.pattern().bars;
    std::vector<Segment> bars;
    for (int i = 1; i <= count; i++) bars.push_back({Icon::None, std::to_string(i), tr("studio_bar_page", {{"n", i}})});
    const float w = segmentsWidth(u, bars);
    if (w + 230 < head.w) {
      const Rect box = head.cutLeft(w, 8).centered(w, 24);
      at("bars", box);
      if (const int go = segments(u, makeId("studio-bar"), box, bars, bar); go >= 0) bar = go;
    } else {
      std::vector<std::string> names;
      for (const Segment& b : bars) names.push_back(b.text);
      const float list = pickWidth(u, names);
      pick(u, makeId("studio-bar"), head.cutLeft(list, 8).centered(list, 24), names, bar, later([](State& s, int i) { s.bar = std::min(i, s.desk.project.pattern().bars - 1); }));
    }
    std::vector<int> lengths{4, 8, 16, 32};
    if (std::find(lengths.begin(), lengths.end(), count * 4) == lengths.end()) lengths.push_back(count * 4);
    std::sort(lengths.begin(), lengths.end());
    std::vector<std::string> names;
    for (const int beats : lengths) names.push_back(tr("studio_beats", {{"n", beats}}));
    const float list = pickWidth(u, names);
    pick(u, makeId("studio-length"), head.cutLeft(list, 10).centered(list, 24), names,
         static_cast<int>(std::find(lengths.begin(), lengths.end(), count * 4) - lengths.begin()),
         later([lengths](State& s, int i) { s.setBars(lengths[static_cast<size_t>(i)] / 4); }), tr("studio_length_title"));
  }

  const Channel& c = desk.project.channels[desk.channel];
  const SampleEditor::Source sound = c.synth ? SampleEditor::Source{} : source(desk.channel);
  std::string hint = desk.project.pattern().name + " · " + c.name;
  if (page == Page::Sample) hint = c.name + (sound.sound ? " · " + SampleEditor::info(*sound.sound, c.edit) : std::string()) + " · " + std::string(tr("studio_sample_hint"));
  d.text(head, hint, ui(10), color::kFaint, Align::Right);

  const Rect side = r.cutRight(kInstrument);
  if (page == Page::Rack) {
    rack(u, r);
  } else if (page == Page::Piano) {
    piano.draw(u, r, desk, keys);
  } else {
    std::string empty(tr(c.synth ? "studio_sample_none" : c.sound.empty() ? "studio_sample_nosound" : "studio_sample_loading"));
    if (!c.synth && !c.sound.empty() && audio && !audio->loading(desk.channel)) empty = tr("studio_file_failed", {{"name", c.name}});
    sample.draw(u, r, desk, sound, empty, keys);
  }
  if (keys && page != Page::Rack) d.outline(r, fade(color::kGlow, 0.45f));
  instrument(u, side);
}

// ---- the application's side ---------------------------------------------------------

Editor::Editor(App& app)
    : s_(std::make_shared<State>(projectFrom(app.settings.json("studioProject")).value_or(defaultProject()), &app)) {}
Editor::Editor(Project project) : s_(std::make_shared<State>(std::move(project), nullptr)) {}
Editor::~Editor() {
  if (s_->running && s_->audio) s_->play(false);
  s_->save();
}

Desk& Editor::desk() { return s_->desk; }
const Flat& Editor::sequence() const { return s_->flat; }
void Editor::opened() { s_->opened(); }
void Editor::draw(Ui& u, Rect area, bool keys) { s_->draw(u, area, keys); }
void Editor::lane(Ui& u, const Rect& r) { s_->lane(u, r); }
void Editor::update(double shown) { s_->update(shown); }
void Editor::save() { s_->save(); }
void Editor::play(bool on) { s_->play(on); }
bool Editor::playing() const { return s_->running; }
void Editor::importFiles(const std::vector<std::string>& paths) { s_->importFiles(paths); }
Vec2 Editor::place(double tick, int track) const { return s_->arrangement.place(tick, track); }

Rect Editor::where(std::string_view name, int a, int b) const {
  const auto found = s_->places.find(std::string(name) + '/' + std::to_string(a) + '/' + std::to_string(b));
  return found == s_->places.end() ? Rect{} : found->second;
}

}  // namespace omapp::studio
