#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "studio/kit.h"
#include "studio/project.h"
#include "studio/sample_editor.h"
#include "view/app.h"

namespace omapp::studio {

// The upper half of the 128 sampler slots belongs to the Studio.
// A completion is accepted only for the request still occupying its slot.
class EditorAudio : public std::enable_shared_from_this<EditorAudio> {
  static constexpr int base = kSampleSlots - static_cast<int>(kMaxChannels);
  static_assert(base >= kPads);
  struct Slot {
    std::string source;
    SampleEdit edit;
    SampleEditor::Source original;
    uint32_t request = 0;
    bool loading = false, loaded = false;
    std::optional<Cmd> asked;  // the note to play as soon as it is there
  };
  struct Prepared {
    SampleEditor::Source original;
    SoundPtr rendered;
  };
  App& app;
  std::array<Slot, kMaxChannels> slots{};
  std::array<std::string, kMaxChannels> channelStates{};
  std::array<std::string, kMaxChannels> patches{};
  size_t count = kMaxChannels;
  double tempo = -1;
  uint32_t epoch = 0;
  std::optional<Flat> sent;

  static int slotNumber(size_t index) { return base + static_cast<int>(index); }
  std::string resolve(const std::string& sound) const {
    if (!sound.starts_with("pad:")) return sound;
    for (size_t i = 0; i < app.samples.size(); ++i) {
      if (sound == "pad:" + std::to_string(i)) {
        const auto& pad = app.samples[i];
        return pad.path.empty() ? std::string{} : "file:" + pad.path;
      }
    }
    return {};
  }
  static Prepared prepare(const std::string& source, const SampleEdit& edit, SampleEditor::Source original) {
    if (!original.sound) {
      if (source.starts_with("kit:")) original.sound = makeKitSound(source.substr(4));
      else if (source.starts_with("file:")) {
        std::string error;
        original.sound = readSound(source.substr(5), 0, &error);
      }
      if (original.sound) original.peaks = std::make_shared<Peaks>(buildPeaks(*original.sound));
    }
    if (!original.sound) return {};
    auto rendered = edit.identity() ? original.sound : renderSample(*original.sound, edit);
    return {std::move(original), std::move(rendered)};
  }
  // The engine is accessed only on the interface thread, so stopping the
  // application cannot invalidate a pointer held by a decoding worker.
  static bool upload(om::Engine& engine, uint32_t request, const Sound& sound) {
    if (!sound.frames() || (!sound.right.empty() && sound.right.size() != sound.frames())) return false;
    om::PcmDesc desc;
    desc.loadId = request;
    desc.epoch = engine.epoch();
    desc.kind = om::PcmKind::Sample;
    desc.sourceChannels = sound.channels();
    desc.sampleRate = sound.rate;
    desc.frames = static_cast<int64_t>(sound.frames());
    constexpr size_t chunk = static_cast<size_t>(om::TrackBuffer::kChunkFrames);
    std::vector<float> stereo(sound.channels() == 2 ? 2 * chunk : 0);
    if (engine.pcmBegin(desc) != om::PcmError::None) return false;
    for (size_t at = 0; at < sound.frames(); at += chunk) {
      const size_t n = std::min(chunk, sound.frames() - at);
      const float* data = sound.left.data() + at;
      if (sound.channels() == 2) {
        std::copy_n(data, n, stereo.data());
        std::copy_n(sound.right.data() + at, n, stereo.data() + n);
        data = stereo.data();
      }
      if (engine.pcmWrite(request, static_cast<int64_t>(at), static_cast<int>(n), sound.channels(), data) != om::PcmError::None) {
        engine.pcmAbort(request);
        return false;
      }
    }
    if (engine.pcmEnd(request) == om::PcmError::None) return true;
    engine.pcmAbort(request);
    return false;
  }
  void failed(size_t i) {
    slots[i].loading = false;
    app.flash(tr("studio_file_failed", {{"name", sys::fileName(slots[i].source.substr(slots[i].source.find(':') + 1))}}));
  }
  // The same sound, already read for another channel.
  SampleEditor::Source known(const std::string& source) const {
    for (const Slot& s : slots) {
      if (s.source == source && s.original.sound) return s.original;
    }
    return {};
  }
  void clear(size_t i) {
    if (slots[i].loaded) app.mix.client.send(Cmd("sampler.clear").num("slot", slotNumber(i)));
    slots[i] = {};
  }
  void load(size_t i, const Channel& c) {
    auto& slot = slots[i];
    const std::string source = resolve(c.sound);
    if (slot.source == source && slot.edit == c.edit) return;
    auto original = known(source);
    clear(i);
    slot.source = source;
    slot.edit = c.edit;
    slot.original = original;
    if (source.empty()) return;
    const uint32_t request = app.mix.newLoadId();
    slot.request = request;
    slot.loading = true;
    app.workers.run([source, edit = c.edit, original] { return prepare(source, edit, original); },
      [weak = weak_from_this(), i, request](Prepared result) {
        const auto self = weak.lock();
        if (!self || self->slots[i].request != request) return;
        auto& current = self->slots[i];
        current.original = std::move(result.original);
        auto& client = self->app.mix.client;
        auto* engine = client.engine();
        if (!engine || engine->epoch() != self->epoch) return;
        if (!result.rendered || !upload(*engine, request, *result.rendered)) {
          self->failed(i);
          return;
        }
        current.loaded = true;
        current.loading = false;
        client.request(Cmd("sampler.load").num("slot", slotNumber(i)).num("loadId", request),
          [weak, i, request](const Json& reply) {
            const auto owner = weak.lock();
            if (!owner || owner->slots[i].request != request || reply["ok"].asBool()) return;
            owner->slots[i].loaded = false;
            if (auto* engineNow = owner->app.mix.client.engine()) engineNow->pcmAbort(request);
            owner->failed(i);
          });
        if (current.asked) client.send(*std::exchange(current.asked, {}));
      });
  }
  void channel(const Project& project, size_t i) {
    auto& client = app.mix.client;
    const double index = static_cast<double>(i);
    if (i >= project.channels.size()) {
      clear(i);
      patches[i].clear();
      channelStates[i].clear();
      client.send(Cmd("seq.channel").num("channel", index).str("kind", "none"));
      return;
    }
    const auto& c = project.channels[i];
    if (c.synth) {
      if (!slots[i].source.empty()) clear(i);
      const auto patch = toJson(c.patch);
      const auto signature = om::json::stringify(patch);
      if (patches[i] != signature) {
        Cmd cmd("seq.synth");
        cmd.num("channel", index);
        for (const auto& key : patch.keys()) cmd.raw(key, om::json::stringify(patch[key]));
        client.send(cmd);
        patches[i] = signature;
      }
    } else {
      patches[i].clear();
      load(i, c);
    }
    const bool muted = silent(project, i);
    const std::string signature = format("%d/%d/%.17g/%.17g/%d/%d/%d", static_cast<int>(c.synth), c.root, c.gain, c.pan,
                                         static_cast<int>(muted), static_cast<int>(c.choke), static_cast<int>(c.oneShot));
    if (signature == channelStates[i]) return;
    channelStates[i] = signature;
    Cmd cmd("seq.channel");
    cmd.num("channel", index).str("kind", c.synth ? "synth" : "sample").num("root", c.root)
       .num("gain", c.gain).num("pan", c.pan).flag("mute", muted).flag("choke", c.choke).flag("oneShot", c.oneShot);
    if (!c.synth) cmd.num("slot", slotNumber(i));
    client.send(cmd);
  }
  static std::string noteArray(const Flat& flat) {
    std::string out = "[";
    out.reserve(flat.notes.size() * 24 + 2);
    for (const auto& n : flat.notes) {
      if (out.size() > 1) out += ',';
      out += '[';
      out += std::to_string(n.tick) + ',' + std::to_string(n.length) + ',' + std::to_string(n.channel) + ',' +
             std::to_string(n.pitch) + ',' + std::to_string(n.velocity) + ']';
    }
    out += ']';
    return out;
  }

 public:
  explicit EditorAudio(App& owner) : app(owner) {}
  const SampleEditor::Source& source(size_t i) const { return slots[i].original; }
  bool loading(size_t i) const { return slots[i].loading; }
  void sync(const Project& p, const Flat& flat) {
    auto& client = app.mix.client;
    auto* engine = client.engine();
    if (!engine) return;
    if (epoch != engine->epoch()) {
      epoch = engine->epoch();
      slots = {};
      channelStates = {};
      patches = {};
      count = kMaxChannels;
      sent.reset();
      tempo = -1;
    }
    if (tempo != p.bpm) {
      tempo = p.bpm;
      client.send(Cmd("seq.config").num("bpm", tempo));
    }
    const size_t end = std::min(kMaxChannels, std::max(count, p.channels.size()));
    for (size_t i = 0; i < end; ++i) channel(p, i);
    count = p.channels.size();
    if (sent && *sent == flat) return;
    sent = flat;
    client.request(Cmd("seq.sequence").num("length", flat.length).num("loopStart", flat.loopStart)
                   .num("loopEnd", flat.loopEnd).raw("notes", noteArray(flat)),
      [weak = weak_from_this()](const Json& reply) {
        if (auto self = weak.lock(); self && !reply["ok"].asBool()) {
          self->sent.reset();
          self->app.flash(std::string(tr("seq_native_only")));
        }
      });
  }
  void update(const Project& p, const Flat& flat) {
    const auto* engine = app.mix.client.engine();
    if (!engine) return;
    if (epoch != engine->epoch()) { sync(p, flat); return; }
    for (size_t i = 0; i < p.channels.size(); ++i) {
      const auto& c = p.channels[i];
      if (!c.synth && c.sound.starts_with("pad:") && resolve(c.sound) != slots[i].source) load(i, c);
    }
  }
  void audition(size_t i, int pitch, int velocity, double seconds) {
    Cmd note("seq.note");
    note.num("channel", static_cast<double>(i)).num("pitch", std::clamp(pitch, 0, 127))
        .num("vel", std::clamp(velocity, 1, 127) / 127.).num("dur", std::clamp(seconds, .01, 10.));
    if (slots[i].loading) slots[i].asked = std::move(note);
    else app.mix.client.send(note);
  }
  uint32_t locate(int tick) { return app.mix.client.send(Cmd("seq.locate").num("tick", std::max(0, tick))); }
  uint32_t play(bool on) { return app.mix.client.send(Cmd("seq.play").flag("on", on)); }
};

}  // namespace omapp::studio
