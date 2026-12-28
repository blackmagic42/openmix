// The panels of the Studio: the rack of the channels, the instrument on the
// table, the browser, the list of the keys (owner: app).
// Port of src/js/studio/studio.js.
#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include "studio/editor_state.h"
#include "sys/sys.h"

namespace omapp::studio {

namespace {

constexpr int kShown = kBar / kStep;  // steps of the rack: one bar
constexpr float kRow = 26, kItem = 24, kHead = 30;
constexpr Color kHover = rgba(0xffffff, 0.06f), kEdge = rgba(0xffffff, 0.28f);

std::string signedText(double v) { return (v > 0 ? "+" : "") + std::to_string(std::lround(v)); }
std::string panText(double v) {
  const long n = std::lround(std::fabs(v) * 100);
  return n == 0 ? "C" : std::to_string(n) + (v < 0 ? " L" : " R");
}
std::string fadeText(double v) { return v <= 0.0011 ? "0" : v >= 1 ? fixed(v, 2) + " s" : std::to_string(std::lround(v * 1000)) + " ms"; }

// ---- the instrument on the table: sections of small controls, side by side while they fit

struct SynthDial {
  std::string_view key;
  float om::SynthPatch::*value;
  double min, max;
  bool log = false, bipolar = false;
};
constexpr std::array<SynthDial, 15> kSynthDials{{{"sub", &om::SynthPatch::sub, 0, 1},
                                                 {"mix2", &om::SynthPatch::mix2, 0, 1},
                                                 {"detune", &om::SynthPatch::detune, -50, 50, false, true},
                                                 {"cutoff", &om::SynthPatch::cutoff, 40, 18000, true},
                                                 {"resonance", &om::SynthPatch::resonance, 0, 0.95},
                                                 {"envAmount", &om::SynthPatch::envAmount, -4, 5, false, true},
                                                 {"keyTrack", &om::SynthPatch::keyTrack, 0, 1},
                                                 {"fAttack", &om::SynthPatch::fAttack, 0.001, 2, true},
                                                 {"fDecay", &om::SynthPatch::fDecay, 0.01, 3, true},
                                                 {"fSustain", &om::SynthPatch::fSustain, 0, 1},
                                                 {"attack", &om::SynthPatch::attack, 0.001, 2, true},
                                                 {"decay", &om::SynthPatch::decay, 0.01, 3, true},
                                                 {"sustain", &om::SynthPatch::sustain, 0, 1},
                                                 {"release", &om::SynthPatch::release, 0.01, 3, true},
                                                 {"gain", &om::SynthPatch::gain, 0, 1.5}}};

struct Cell {
  float w, h;
  std::function<void(Rect)> draw;
};
struct Section {
  std::string title;
  float w, h = 0;
  std::vector<Cell> cells;
};

struct Panel {
  Ui& u;
  Editor::State& s;
  Channel& c;
  Color ink;
  std::vector<Section> sections;

  static Font titleFont() { return ui(8.5f, 800, 1.02f); }
  static float widthOf(const Section& x) {
    float w = 9;
    for (const Cell& cell : x.cells) w += cell.w + 9;
    return std::max(w, x.w);
  }
  void section(std::string_view name) {
    const std::string title = upper(tr(name));
    sections.push_back({title, 18 + std::ceil(u.d.width(title, titleFont())) + 1});
  }
  void add(float w, float h, std::function<void(Rect)> draw) {
    Section& x = sections.back();
    x.h = std::max(x.h, 6 + 10 + 5 + h + 8);
    x.cells.push_back({w, h, std::move(draw)});
  }

  // A dial. `set` gets the value while the hand moves it; `heard`: so does the engine, else when it lets go.
  void turn(std::string_view key, std::string_view label, double v, DialStyle style, std::function<void(double)> set, bool heard = true) {
    style.ink = ink;
    style.label = label;
    add(dialWidth(u, label, style.size), style.size + 2 + 11, [this, key, v, style = std::move(style), set = std::move(set), heard](Rect b) {
      s.at(key, b);
      double now = v;
      const Turn t = dial(u, s.grip, makeId("instrument", makeId(key)), b, now, style);
      if (now != v) set(now);
      if (heard || t == Turn::Done) s.apply(t);
    });
  }
  // A control under its name.
  void named(std::string_view key, std::string_view label, float w, float h, std::function<void(Id, Rect)> draw) {
    const std::string words = upper(label);
    add(std::max(w, std::ceil(u.d.width(words, labelFont())) + 1), 11 + 3 + h, [this, key, words, draw = std::move(draw)](Rect b) {
      u.d.text(b.cutTop(11, 3), words, labelFont(), color::kDim, Align::Left, false);
      s.at(key, b);
      draw(makeId("instrument", makeId(key)), b);
    });
  }
  // A list under its name.
  void list(std::string_view key, std::string_view label, std::vector<std::string> names, int on, float most, std::function<void(int)> chosen,
            std::string_view tip = {}) {
    const float w = pickWidth(u, names, most);
    named(key, label, w, 24, [this, names = std::move(names), on, chosen = std::move(chosen), tip](Id id, Rect b) { pick(u, id, b, names, on, chosen, tip); });
  }
  void onOff(std::string_view key, std::string_view label, bool on, std::string_view tip, std::function<void(bool)> set) {
    named(key, label, 30, 16, [this, on, tip, set = std::move(set)](Id id, Rect b) {
      bool now = on;
      if (!flip(u, id, b, now, tip)) return;
      set(now);
      s.commit();
    });
  }

  void synth() {
    const om::SynthPatch usual = presetPatch(c.preset);
    om::SynthPatch& patch = c.patch;
    const auto value = [&](std::string_view key) {
      const SynthDial& x = *std::find_if(kSynthDials.begin(), kSynthDials.end(), [&](const SynthDial& one) { return one.key == key; });
      DialStyle style;
      style.min = x.min;
      style.max = x.max;
      style.log = x.log;
      style.bipolar = x.bipolar;
      style.def = usual.*x.value;
      turn(x.key, tr("studio_syn_" + std::string(key)), patch.*x.value, style, [&patch, field = x.value](double v) { patch.*field = static_cast<float>(v); });
    };
    const auto wave = [&](std::string_view key, uint8_t om::SynthPatch::*field) {
      std::vector<std::string> names;
      for (const std::string_view w : kWaves) names.emplace_back(tr("studio_wave_" + std::string(w)));
      list(key, tr("studio_syn_" + std::string(key)), std::move(names), patch.*field, 112, s.onChannel([field](Editor::State&, Channel& channel, int i) {
             channel.patch.*field = static_cast<uint8_t>(i);
             return true;
           }));
    };
    section("studio_sect_osc1");
    wave("wave1", &om::SynthPatch::wave1);
    value("sub");
    section("studio_sect_osc2");
    wave("wave2", &om::SynthPatch::wave2);
    value("mix2");
    DialStyle octave;
    octave.min = -2;
    octave.max = 2;
    octave.step = 1;
    octave.bipolar = true;
    octave.def = usual.octave2;
    octave.text = signedText;
    turn("octave2", tr("studio_syn_octave2"), patch.octave2, octave, [&patch](double v) { patch.octave2 = static_cast<int8_t>(std::lround(v)); });
    value("detune");
    section("studio_sect_filter");
    for (const std::string_view key : {"cutoff", "resonance", "envAmount", "keyTrack"}) value(key);
    section("studio_sect_fenv");
    for (const std::string_view key : {"fAttack", "fDecay", "fSustain"}) value(key);
    section("studio_sect_amp");
    for (const std::string_view key : {"attack", "decay", "sustain", "release"}) value(key);
    section("studio_sect_out");
    value("gain");
    onOff("mono", tr("studio_syn_mono"), patch.mono != 0, {}, [&patch](bool on) { patch.mono = on ? 1 : 0; });
  }

  // The sounds a channel can take, as the project writes them, and their names.
  std::vector<std::pair<std::string, std::string>> sounds() const {
    std::vector<std::pair<std::string, std::string>> all;
    for (const std::string_view id : kKitSounds) all.emplace_back("kit:" + std::string(id), kitName(id));
    if (s.app) {
      for (size_t i = 0; i < s.app->samples.size(); i++) {
        const std::string sound = "pad:" + std::to_string(i);
        const Sample& pad = s.app->samples[i];
        if (!pad.path.empty()) all.emplace_back(sound, tr("seq_sound_pad", {{"n", i + 1}, {"name", pad.name}}));
        else if (sound == c.sound) all.emplace_back(sound, tr("seq_sound_pad_empty", {{"n", i + 1}}));
      }
    }
    for (const Channel& other : s.desk.project.channels) {
      const bool known = std::any_of(all.begin(), all.end(), [&](const auto& one) { return one.first == other.sound; });
      if (!known && other.sound.starts_with("file:")) all.emplace_back(other.sound, sys::withoutExtension(sys::fileName(other.sound.substr(5))));
    }
    return all;
  }

  void sample() {
    SampleEdit& e = c.edit;
    section("studio_sound");
    const auto all = sounds();
    std::vector<std::string> names;
    int on = -1;
    for (const auto& [sound, name] : all) {
      if (sound == c.sound) on = static_cast<int>(names.size());
      names.push_back(name);
    }
    list("sound", tr("studio_sound"), std::move(names), on, 150, s.onChannel([all](Editor::State&, Channel& channel, int i) {
           channel.sound = all[static_cast<size_t>(i)].first;
           channel.edit = {};
           return true;
         }));
    add(26, 24, [this](Rect b) {
      if (push(u, makeId("instrument-import"), b, Icon::Plus, {}, false, tr("studio_import_title"))) s.askFiles();
    });

    section("studio_sect_tune");
    const int semis = static_cast<int>(std::lround(e.tune / 100.0));
    const auto tune = [&e](double cents) { e.tune = static_cast<int>(std::clamp(std::lround(cents), -2400L, 2400L)); };
    DialStyle pitch;
    pitch.min = -24;
    pitch.max = 24;
    pitch.step = 1;
    pitch.bipolar = true;
    pitch.text = signedText;
    turn("pitch", tr("studio_ed_pitch"), semis, pitch, [tune, cents = e.tune - semis * 100](double v) { tune(v * 100 + cents); }, false);
    DialStyle fine = pitch;
    fine.min = -49;  // 50 would be the next semitone
    fine.max = 49;
    fine.text = [](double v) { return signedText(v) + " ct"; };
    turn("fine", tr("studio_ed_fine"), e.tune - semis * 100, fine, [tune, semis](double v) { tune(semis * 100 + v); }, false);
    named("root", tr("studio_root"), 46, 22, [this](Id id, Rect b) {
      u.d.box(b, color::kInset, color::kLine2, 2);
      NumberStyle style;
      style.max = 127;
      style.align = Align::Left;
      double v = c.root;
      const Turn t = number(u, s.grip, id, b, v, style, tr("studio_root_title"));
      c.root = static_cast<int>(std::lround(v));
      s.apply(t);
    });
    static constexpr std::array<int, 6> kFits{1, 2, 4, 8, 16, 32};
    std::vector<std::string> fits{std::string(tr("studio_ed_fit_none"))};
    for (const int beats : kFits) fits.push_back(tr("studio_beats", {{"n", beats}}));
    list("fit", tr("studio_ed_fit"), std::move(fits), 0, 112, s.onChannel([](Editor::State& state, Channel& channel, int i) {
           const auto index = static_cast<size_t>(&channel - state.desk.project.channels.data());
           const SoundPtr sound = state.source(index).sound;
           if (i < 1 || channel.synth || !sound) return false;
           const auto [first, last] = editRange(*sound, channel.edit);
           const double seconds = static_cast<double>(last - first) / sound->rate;
           const double cents = 1200 * std::log2(seconds / (kFits[static_cast<size_t>(i) - 1] * 60 / state.bpmNow()));
           if (!(std::fabs(cents) <= 2400)) {
             state.flash(std::string(tr("studio_ed_fit_far")));
             return false;
           }
           channel.edit.tune = static_cast<int>(std::lround(cents));
           return true;
         }), tr("studio_ed_fit_title"));

    section("studio_sect_shape");
    DialStyle gain;
    gain.max = 2;
    gain.def = 1;
    gain.text = percent;
    turn("sample-gain", tr("studio_ed_gain"), e.gain, gain, [&e](double v) { e.gain = v; }, false);
    DialStyle fade;  // its lowest position is no fade
    fade.min = fade.def = 0.001;
    fade.max = 5;
    fade.log = true;
    fade.text = fadeText;
    turn("fadein", tr("studio_ed_fadein"), std::max(0.001, e.fadeIn), fade, [&e](double v) { e.fadeIn = v <= 0.0011 ? 0 : v; }, false);
    turn("fadeout", tr("studio_ed_fadeout"), std::max(0.001, e.fadeOut), fade, [&e](double v) { e.fadeOut = v <= 0.0011 ? 0 : v; }, false);

    section("studio_playback");
    onOff("reverse", tr("studio_ed_reverse"), e.reverse, {}, [&e](bool on) { e.reverse = on; });
    onOff("normalize", tr("studio_ed_normalize"), e.normalize, tr("studio_ed_normalize_title"), [&e](bool on) { e.normalize = on; });
    onOff("oneshot", tr("studio_oneshot"), c.oneShot, tr("studio_oneshot_title"), [this](bool on) { c.oneShot = on; });
    onOff("choke", tr("studio_choke"), c.choke, tr("studio_choke_title"), [this](bool on) { c.choke = on; });
  }

  // The sections in lines, from the top of r; its height. Drawn, or only measured.
  float flow(const Rect& r, bool drawn) const {
    float y = r.y;
    for (size_t i = 0; i < sections.size();) {
      size_t end = i;
      float w = 0, h = 0;
      for (; end < sections.size(); end++) {
        const float next = widthOf(sections[end]) + (end > i ? 10.0f : 0.0f);
        if (end > i && w + next > r.w) break;
        w += next;
        h = std::max(h, sections[end].h);
      }
      for (float x = r.x; i < end; i++) {
        const Section& one = sections[i];
        const Rect box{x, y, widthOf(one), h};
        x += box.w + 10;
        if (!drawn) continue;
        u.d.box(box, color::kSurface, color::kLine, 4);
        u.d.text({box.x + 9, box.y + 6, box.w - 10, 10}, one.title, titleFont(), ink);
        float left = box.x + 9;
        for (const Cell& cell : one.cells) {
          cell.draw({left, box.bottom() - 8 - cell.h, cell.w, cell.h});
          left += cell.w + 9;
        }
      }
      y += h + 8;
    }
    return y - 8 - r.y;
  }
};

// ---- the keys, as the help lists them

struct Shortcut {
  std::string_view keys, id;
};
constexpr std::array<Shortcut, 34> kShortcuts{{{"Space", "play"},
                                               {"Home", "home"},
                                               {"L", "mode"},
                                               {"Tab", "tab"},
                                               {"F5", "arr"},
                                               {"F6", "rack"},
                                               {"F7", "roll"},
                                               {"F8", "browser"},
                                               {"F4", "newpat"},
                                               {"+ / −", "patnav"},
                                               {"P", "draw"},
                                               {"B", "paint"},
                                               {"C", "slice"},
                                               {"D", "delete"},
                                               {"E", "select"},
                                               {"T", "mute"},
                                               {"Ctrl+Z", "undo"},
                                               {"Ctrl+Y / Ctrl+Shift+Z", "redo"},
                                               {"Ctrl+S", "save"},
                                               {"Del", "del"},
                                               {"Ctrl+A", "all"},
                                               {"Ctrl+C / X / V", "clip"},
                                               {"Ctrl+D / Ctrl+B", "dup"},
                                               {"Ctrl+Q / Ctrl+U", "quant"},
                                               {"Ctrl+E", "split"},
                                               {"Ctrl+L", "loopsel"},
                                               {"0", "mute0"},
                                               {"F9", "sample"},
                                               {"← → ↑ ↓", "arrows"},
                                               {"Shift / Ctrl + ↑ ↓", "octave"},
                                               {"Alt", "nosnap"},
                                               {"Ctrl + wheel", "zoom"},
                                               {"Shift + wheel", "scrollx"},
                                               {"F1", "help"}}};

void keyBoxes(DrawList& d, Rect line, std::string_view keys) {
  const Font font = display(10, 700);
  while (!keys.empty()) {
    const size_t cut = keys.find(" / ");
    std::string one(keys.substr(0, cut));
    keys = cut == std::string_view::npos ? std::string_view() : keys.substr(cut + 3);
    if (const size_t wheel = one.find("wheel"); wheel != std::string::npos && french()) one.replace(wheel, 5, "molette");
    const float w = std::max(18.0f, std::ceil(d.width(one, font)) + 12);
    const Rect box = line.cutLeft(w, 4).centered(w, 19);
    d.box(box, color::kRaised, color::kLine2, 3);
    d.box({box.x + 2, box.bottom() - 2, box.w - 4, 1}, color::kLine2);
    d.text({box.x, box.y, box.w, box.h - 1}, one, font, color::kText, Align::Center, false);
  }
}

}  // namespace

Rect paneHead(Ui& u, const Rect& r) {
  u.d.box(r, rgb(0x15181e));
  u.d.box({r.x, r.bottom() - 1, r.w, 1}, color::kLine);
  return r.inset(8, 0);
}

void panelTitle(Ui& u, Rect& line, Icon i, std::string_view text) {
  const Font font = ui(9.5f, 800, 0.95f);
  const std::string words = upper(text);
  if (i != Icon::None) icon(u.d, line.cutLeft(14, 6), i, 14, color::kDim);
  u.d.text(line.cutLeft(std::ceil(u.d.width(words, font)) + 1, 10), words, font, color::kDim, Align::Left, false);
}

// ---- a name typed in its place ------------------------------------------------------

void Editor::State::rename(Ui& u, const std::string& id, const std::string& name) {
  naming = {id, name};
  u.setFocus(makeId("studio-name"), true);
}

bool Editor::State::typing(Ui& u, const Rect& r, const std::string& id, std::string& name) {
  if (naming.id != id) return false;
  const Id field = makeId("studio-name");
  const bool enter = u.keyPressed(key::Enter), escape = !enter && u.keyPressed(key::Escape);
  TextFieldStyle s;
  s.font = ui(11);
  s.maxLength = 4 * kLongestName;
  at("name", r);
  textField(u, field, r, naming.text, s);
  if (!enter && !escape && u.focus() == field) return true;
  const std::string typed = shortName(naming.text);
  naming = {};
  if (u.focus() == field) u.setFocus(0);
  if (escape || typed.empty() || typed == name) return true;
  name = typed;
  commit();
  return true;
}

// ---- the rack -----------------------------------------------------------------------

bool Editor::State::setStep(size_t channel, int step, bool on) {
  const auto bit = static_cast<uint16_t>(1u << step);
  if (((lit[channel] & bit) != 0) == on) return false;
  std::vector<Note>& notes = desk.project.pattern().notes;
  const int from = bar * kBar + step * kStep;
  if (on) {
    if (notes.size() >= kMaxNotes) return false;
    Note n;
    n.channel = static_cast<int>(channel);
    n.tick = from;
    n.pitch = desk.project.channels[channel].root;
    notes.push_back(n);
  } else {
    std::erase_if(notes, [&](const Note& n) { return n.channel == static_cast<int>(channel) && n.tick >= from && n.tick < from + kStep; });
  }
  lit[channel] ^= bit;
  return true;
}

// A fast hand jumps over steps: they are painted too.
void Editor::State::paint(int step) {
  const int way = step < stroke.step ? -1 : 1;
  for (int i = stroke.step;; i += way) {
    if (setStep(static_cast<size_t>(stroke.channel), i, stroke.on)) stroke.dirty = true;
    if (i == step) break;
  }
  stroke.step = step;
  if (stroke.dirty) live();
}

void Editor::State::rack(Ui& u, Rect r) {
  if (stroke.channel >= 0 && !u.busy()) {  // its button came up elsewhere
    if (std::exchange(stroke, {}).dirty) commit();
  }
  const auto& channels = desk.project.channels;
  const int from = bar * kBar;
  lit = {};
  for (const Note& n : desk.project.pattern().notes) {
    if (n.tick < from || n.tick >= from + kBar || static_cast<size_t>(n.channel) >= channels.size()) continue;
    lit[static_cast<size_t>(n.channel)] |= static_cast<uint16_t>(1u << ((n.tick - from) / kStep));
  }
  const float content = 12 + static_cast<float>(channels.size()) * (kRow + 1);
  u.d.box(r, color::kSurface);
  u.d.pushClip(r);
  const float y = r.y + 6 - scrollArea(u, makeId("studio-rack"), r, content, rackScroll);
  const float w = r.w - 16 - (content > r.h ? 6 : 0);
  for (size_t i = 0; i < channels.size(); i++) {
    const Rect row{r.x + 8, y + static_cast<float>(i) * (kRow + 1), w, kRow};
    const bool away = row.bottom() < r.y || row.y > r.bottom();
    if (!away || static_cast<int>(i) == stroke.channel || channels[i].id == naming.id) rackRow(u, row, i);
  }
  u.d.popClip();
}

void Editor::State::rackRow(Ui& u, Rect r, size_t index) {
  DrawList& d = u.d;
  Channel& c = desk.project.channels[index];
  const uint64_t n = index;
  const int number = static_cast<int>(index);
  const Color ink = rgb(c.color);
  const bool mine = index == desk.channel;
  const bool over = intersect(r, d.clip()).contains(u.mx, u.my) && !u.menuOpen() && !u.dialogOpen();
  if (mine) d.box(r, rgba(0xffffff, 0.045f), 3);

  const Rect name = r.cutLeft(128, 5).centered(128, 22);
  at("channel", name, number);
  if (!typing(u, name.centered(128, 20), c.id, c.name)) {
    const Hit h = u.hit(makeId("rack-name", n), name);
    d.box(name, mine ? ink : color::kRaised, mine ? ink : h.hover ? kEdge : color::kLine);
    if (!mine) d.box({name.x, name.y, 3, name.h}, ink);
    icon(d, {name.x + 10, name.y, 12, name.h}, c.synth ? Icon::Wave : Icon::Drum, 12, mine ? color::kOnAccent : ink);
    d.text({name.x + 28, name.y, name.w - 36, name.h}, c.name, ui(10.5f, 600), mine ? color::kOnAccent : color::kText);
    u.tip(h, tr("studio_channel_title"));
    if (h.doubleClicked) {
      rename(u, c.id, c.name);
    } else if (h.pressed) {
      select(index);
      if (audio) audio->audition(index, c.root, 89, 0.3);
    }
  }

  PushStyle s;
  s.font = ui(9, 700, 0.36f);
  s.on = color::kWarn;
  const Rect mute = r.cutLeft(20, 5).centered(20, 20), solo = r.cutLeft(20, 5).centered(20, 20);
  at("mute", mute, number);
  at("solo", solo, number);
  if (push(u, makeId("rack-mute", n), mute, Icon::None, "M", c.mute, tr("seq_mute_title"), s)) {
    c.mute = !c.mute;
    commit();
  }
  s.on = color::kPlay;
  if (push(u, makeId("rack-solo", n), solo, Icon::None, "S", c.solo, tr("studio_solo_title"), s)) {
    c.solo = !c.solo;
    commit();
  }

  DialStyle v;
  v.size = 22;
  v.ink = ink;
  v.max = 1.5;
  v.def = 1;
  v.title = tr("seq_vol_title");
  v.text = percent;
  apply(dial(u, grip, makeId("rack-gain", n), r.cutLeft(22, 5), c.gain, v));
  v.min = -1;
  v.max = 1;
  v.def = 0;
  v.bipolar = true;
  v.title = tr("studio_pan_title");
  v.text = panText;
  apply(dial(u, grip, makeId("rack-pan", n), r.cutLeft(22, 5), c.pan, v));

  // One widget for the whole strip: a stroke goes over the steps without letting go.
  r.cutRight(2);
  const Rect bin = r.cutRight(24, 5);
  r.cutLeft(4);
  const Rect strip = r.centered(r.w, 20);
  const float cell = (strip.w - (kShown - 1) * 2 - (kShown / 4 - 1) * 4) / kShown;
  const auto left = [&](int i) { return strip.x + static_cast<float>(i) * (cell + 2) + static_cast<float>(i / 4) * 4; };
  int step = kShown - 1;  // under the mouse
  while (step > 0 && u.mx < left(step) - 1) step--;
  const Hit h = u.hit(makeId("rack-steps", n), strip);
  if (stroke.channel < 0 && (h.pressed || h.rightClicked)) {
    stroke = {number, step, h.pressed && !(lit[index] >> step & 1), h.rightClicked, false};
    paint(step);
    if (stroke.on && audio) audio->audition(index, c.root, 102, 0.3);
  } else if (stroke.channel == number) {
    if (step != stroke.step) paint(step);
    const Event* e = u.pending();
    const bool up = stroke.right ? !h.rightHeld || (e && e->type == Event::Release && e->button == 1) : !h.held || h.released;
    if (up && std::exchange(stroke, {}).dirty) commit();
  }
  for (int i = 0; i < kShown; i++) {
    const float x = std::round(left(i));
    const Rect b{x, strip.y, std::round(left(i) + cell) - x, strip.h};
    const bool on = lit[index] >> i & 1;
    at("step", b, number, i);
    if (on) d.shadow(b, ink, 6, 0, 0, -1, 0, false);
    d.box(b, on ? ink : i % 4 ? rgb(0x1c1f27) : rgb(0x262a34), h.hover && i == step ? rgba(0xffffff, 0.3f) : on ? ink : rgba(0xffffff, 0.06f));
  }

  if (!over || desk.project.channels.size() < 2) return;
  const Hit gone = u.hit(makeId("rack-delete", n), bin);
  icon(d, bin, Icon::Trash, 16, gone.hover ? rgb(0xff7a7a) : fade(color::kDim, 0.7f));
  u.tip(gone, tr("studio_channel_delete"));
  if (gone.clicked) dropChannel(index);
}

// ---- the instrument -----------------------------------------------------------------

void Editor::State::instrument(Ui& u, Rect r) {
  DrawList& d = u.d;
  Channel& c = desk.project.channels[desk.channel];
  Panel panel{u, *this, c, rgb(c.color), {}};
  d.box(r, rgb(0x101216));
  d.box(r.cutLeft(1), rgb(0x000000));
  Rect head = paneHead(u, r.cutTop(kHead));
  d.box(head.cutLeft(8, 7).centered(8, 8), panel.ink, 2);
  if (c.synth) {
    std::vector<std::string> presets;
    int on = -1;
    for (const std::string_view id : kPresets) {
      if (id == c.preset) on = static_cast<int>(presets.size());
      presets.push_back(presetName(id));
    }
    const float w = pickWidth(u, presets);
    const Rect box = head.cutRight(w, 8).centered(w, 24);
    at("preset", box);
    pick(u, makeId("instrument-preset"), box, presets, on, onChannel([](State&, Channel& channel, int i) {
           channel.preset = kPresets[static_cast<size_t>(i)];
           channel.patch = presetPatch(channel.preset);
           return true;
         }), tr("studio_preset"));
    panel.synth();
  } else {
    panel.sample();
  }
  d.text(head, c.name, ui(11, 700), color::kText);

  Rect body{r.x + 10, r.y + 8, r.w - 20, 0};
  float content = panel.flow(body, false) + 18;
  if (content > r.h) {  // the bar takes its place
    body.w -= 6;
    content = panel.flow(body, false) + 18;
  }
  d.pushClip(r);
  body.y -= scrollArea(u, makeId("studio-instrument"), r, content, panelScroll);
  panel.flow(body, true);
  d.popClip();
}

// ---- the browser --------------------------------------------------------------------

void Editor::State::browse(Ui& u, Rect r) {
  DrawList& d = u.d;
  d.box(r, color::kSurface);
  d.box(r.cutRight(1), rgb(0x000000));
  std::vector<size_t> pads;
  for (size_t i = 0; app && i < app->samples.size(); i++) {
    if (!app->samples[i].path.empty()) pads.push_back(i);
  }
  constexpr float kTitle = 22;
  const auto items = [](size_t count) { return static_cast<float>(count) * kItem; };
  const float patterns = kHead + 4 + items(desk.project.patterns.size()) + 8;
  const float content = patterns + kHead + 4 + 2 + kItem + 4 + kTitle + items(kPresets.size()) + kTitle + items(kKitSounds.size()) +
                        (pads.empty() ? 0 : kTitle + items(pads.size())) + 8;
  d.pushClip(r);
  const float top = r.y - scrollArea(u, makeId("studio-browser"), r, content, browserScroll);
  const float w = r.w - (content > r.h ? 9 : 0);
  float y = top + kHead + 4;
  const auto next = [&](float h) {
    const Rect b{r.x + 4, y, w - 8, h};
    y += h;
    return b;
  };
  const auto seen = [&](const Rect& b) { return b.bottom() > r.y && b.y < r.bottom(); };

  for (size_t i = 0; i < desk.project.patterns.size(); i++) {
    const Rect b = next(kItem);
    Pattern& p = desk.project.patterns[i];
    if (!seen(b) && naming.id != p.id) continue;
    at("pattern", b, static_cast<int>(i));
    if (typing(u, {b.x + 14, b.y + 2, b.w - 16, 20}, p.id, p.name)) continue;
    const Hit h = u.hit(makeId("browser-pattern", i), b);
    const bool on = i == desk.project.current;
    d.box(b, on ? fade(color::kGlow, 0.16f) : h.hover ? kHover : Color{}, on ? fade(color::kGlow, 0.45f) : Color{});
    Rect line = b.inset(9, 0);
    d.box(line.cutLeft(8, 7).centered(8, 8), rgb(patternColor(desk.project, p.id)), 2);
    const std::string bars = tr("studio_bars_n", {{"n", p.bars}});
    d.text(line.cutRight(std::ceil(d.width(bars, ui(9.5f))) + 1, 6), bars, ui(9.5f), color::kFaint);
    d.text(line, p.name, ui(11), color::kText);
    u.tip(h, tr("studio_pattern_item_title"));
    if (h.doubleClicked) rename(u, p.id, p.name);
    else if (h.clicked) choosePattern(i);
  }
  const float second = y + 8;  // the other part

  y = second + kHead + 4 + 2;
  if (const Rect b = next(kItem); seen(b)) {
    const Hit h = u.hit(makeId("browser-import"), b);
    if (h.hover) d.box(b, fade(color::kGlow, 0.12f));
    d.dashes(b, fade(color::kGlow, 0.5f));
    Rect line = b.inset(9, 0);
    icon(d, line.cutLeft(13, 7), Icon::Plus, 13, color::kAccent);
    d.text(line, tr("studio_import"), ui(11), color::kAccent);
    u.tip(h, tr("studio_import_title"));
    if (h.clicked) askFiles();
  }
  y += 4;
  const auto title = [&](std::string_view name) {
    const Rect b = next(kTitle);
    d.text({b.x + 8, b.y + 8, b.w - 8, 11}, upper(tr(name)), ui(8.5f, 700, 0.85f), color::kFaint);
  };
  const auto sound = [&](std::string_view kind, size_t i, Icon picture, const std::string& name) {
    const Rect b = next(kItem);
    if (!seen(b)) return false;
    at(kind, b, static_cast<int>(i));
    const Hit h = u.hit(makeId(kind, i), b);
    if (h.hover) d.box(b, kHover);
    Rect line = b.inset(9, 0);
    icon(d, line.cutLeft(13, 7), picture, 13, color::kDim);
    const Rect plus = line.cutRight(11, 7);
    if (h.hover) icon(d, plus, Icon::Plus, 11, color::kDim);
    d.text(line, name, ui(11), color::kText);
    u.tip(h, tr("studio_instrument_add_title"));
    return h.clicked;
  };
  title("studio_add_synth");
  for (size_t i = 0; i < kPresets.size(); i++) {
    const std::string name = presetName(kPresets[i]);
    if (sound("add-synth", i, Icon::Wave, name)) addChannel(synthChannel(kPresets[i], name, nextColor()));
  }
  title("studio_add_kit");
  for (size_t i = 0; i < kKitSounds.size(); i++) {
    const std::string name = kitName(kKitSounds[i]);
    if (sound("add-kit", i, Icon::Drum, name)) addChannel(sampleChannel("kit:" + std::string(kKitSounds[i]), name, nextColor()));
  }
  if (!pads.empty()) title("studio_add_pads");
  for (const size_t i : pads) {
    const std::string name = app->samples[i].name;
    if (sound("add-pad", i, Icon::Drum, tr("seq_sound_pad", {{"n", i + 1}, {"name", name}}))) {
      addChannel(sampleChannel("pad:" + std::to_string(i), shortName(name), nextColor()));
    }
  }

  // Their titles stay in view, above what goes under them.
  const auto head = [&](std::string_view name, float at) {
    const Rect b{r.x, at, w, kHead};
    u.block(makeId(name), b);
    Rect line = paneHead(u, b);
    panelTitle(u, line, Icon::None, tr(name));
    return line;
  };
  Rect line = head("studio_patterns", std::min(std::max(r.y, top), second - kHead));
  PushStyle ghost;
  ghost.ghost = true;
  if (push(u, makeId("browser-new"), line.cutRight(26).centered(26, 24), Icon::Plus, {}, false, withKey("studio_pattern_new", "F4"), ghost)) addPattern(false);
  head("studio_instruments", std::max(r.y, second));
  d.popClip();
}

// ---- the keys -----------------------------------------------------------------------

void Editor::State::showHelp(Ui& u) {
  if (help && u.dialogOpen(help)) return;
  help = u.dialog([weak = weak_from_this()](Ui& ui) {
    if (const auto self = weak.lock()) self->drawHelp(ui);
    else ui.closeDialog();
  });
}

void Editor::State::drawHelp(Ui& u) {
  DrawList& d = u.d;
  constexpr float kLine = 26, kWords = 15.5f, kKeys = 150;
  const Font font = ui(11.5f);
  const float width = std::round(std::min(760.0f, u.screen.w * 0.92f)), column = (width - 2 - 32 - 28) / 2;
  // Two shortcuts per row, the longest explanations on two lines.
  std::array<std::vector<std::string>, kShortcuts.size()> words;
  std::array<float, (kShortcuts.size() + 1) / 2> rows{};
  float content = 24;
  for (size_t i = 0; i < kShortcuts.size(); i++) {
    words[i] = wrapText(d, tr("studio_sc_" + std::string(kShortcuts[i].id)), font, column - kKeys - 10);
    rows[i / 2] = std::max({rows[i / 2], kLine, static_cast<float>(words[i].size()) * kWords});
  }
  for (const float row : rows) content += row;
  const Hit out = u.hit(makeId("studio-help-out"), u.screen);
  d.box(u.screen, rgba(0x000000, 0.55f));
  const Rect box = u.screen.centered(width, std::round(std::min(kHead + 2 + content, u.screen.h * 0.86f)));
  u.block(makeId("studio-help-box"), box);
  d.shadow(box, rgba(0x000000, 0.6f), 40, 0, 16, 0, 6, false);
  d.box(box, color::kSurface, color::kLine2, 6);
  Rect body = box.inset(1);
  Rect head = body.cutTop(kHead);
  d.box(head, rgb(0x15181e), 5);
  d.box({head.x, head.bottom() - 1, head.w, 1}, color::kLine);
  head = head.inset(10, 0);
  PushStyle ghost;
  ghost.ghost = true;
  const bool shut = push(u, makeId("studio-help-close"), head.cutRight(26).centered(26, 24), Icon::Close, {}, false, tr("close"), ghost);
  panelTitle(u, head, Icon::Keyboard, tr("studio_help"));

  d.pushClip(body);
  float y = body.y + 12 - scrollArea(u, makeId("studio-help-list"), body, content, helpScroll);
  for (size_t i = 0; i < kShortcuts.size(); i++) {
    const float row = rows[i / 2];
    Rect line{body.x + 16 + static_cast<float>(i % 2) * (column + 28), y, column, row};
    keyBoxes(d, line.cutLeft(kKeys, 10), kShortcuts[i].keys);
    line = line.centered(line.w, static_cast<float>(words[i].size()) * kWords);
    for (const std::string& part : words[i]) d.text(line.cutTop(kWords), part, font, color::kText);
    if (i % 2) y += row;
  }
  d.popClip();
  if (shut || out.pressed || u.keyPressed(key::F1)) u.closeDialog();
}

}  // namespace omapp::studio
