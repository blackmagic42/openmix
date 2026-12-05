// The Studio's sequencer (owner: mixer): see om/sequencer.h and SPEC.md
// §10.10. Each block it turns the master beat clock (or its own free-running
// clock) into the tick interval the block covers, splits it where the loop
// region wraps, and starts the notes of every segment on their exact frame.
#include "om/sequencer.h"

#include <cmath>

namespace om {

namespace {
// The master's bar phase may differ by this much (ticks) from the position
// before it counts as a JUMP (seek, hot cue, short loop, another master).
// The sync servo and tempo moves stay far below (0.05 beat = 25 ms at 120 BPM).
constexpr double kJumpTicks = 0.05 * kSeqTicksPerBeat;

inline double barWrap(double x) noexcept { return x - kSeqTicksPerBar * std::round(x / kSeqTicksPerBar); }
}  // namespace

void Sequencer::reset() noexcept {
  for (SeqChannel& c : channels_) c = SeqChannel();
  bpm_ = 120.0;
  playing_ = false;
  following_ = false;
  primed_ = false;
  pos_ = 0.0;
  shift_ = 0.0;
  cursor_ = 0;
  sinceNote_ = 1 << 30;
  voice_ = 0;
  started_ = 0;
}

size_t Sequencer::lowerBound(double tick) const noexcept {
  if (!seq_) return 0;
  const std::vector<SeqNote>& notes = seq_->notes;
  size_t lo = 0, hi = notes.size();
  while (lo < hi) {
    const size_t mid = lo + (hi - lo) / 2;
    if (static_cast<double>(notes[mid].tick) < tick) lo = mid + 1;
    else hi = mid;
  }
  return lo;
}

// Brings the position into the loop region; what it moves by is kept in
// shift_, so the phase against the master's bar does not change.
void Sequencer::wrapIntoLoop() noexcept {
  if (!seq_) return;
  const double l0 = seq_->loopStart, len = static_cast<double>(seq_->loopEnd) - l0;
  if (!(len > 0)) return;
  if (pos_ >= l0 && pos_ < l0 + len) return;
  const double k = std::floor((pos_ - l0) / len);
  pos_ -= k * len;
  shift_ = barWrap(shift_ + k * len);
}

const Sequence* Sequencer::attach(const Sequence* s) noexcept {
  const Sequence* old = seq_;
  seq_ = s;
  // The position continues (an edit while playing): only the cursor is found again.
  if (seq_) {
    wrapIntoLoop();
    cursor_ = lowerBound(pos_);
  } else {
    cursor_ = 0;
  }
  return old;
}

void Sequencer::setChannel(int channel, const SeqChannel& c) noexcept {
  if (channel < 0 || channel >= kSeqChannels) return;
  SeqChannel v = c;
  if (v.slot < -1 || v.slot >= kMaxSamplerSlots) v.slot = -1;
  v.gain = v.gain >= 0.0f ? (v.gain <= 4.0f ? v.gain : 4.0f) : 0.0f;  // (NaN -> 0)
  if (v.pan < -1.0f) v.pan = -1.0f;
  else if (v.pan > 1.0f) v.pan = 1.0f;
  else if (!(v.pan == v.pan)) v.pan = 0.0f;  // NaN
  if (v.root > 127) v.root = 127;
  channels_[channel] = v;
}

void Sequencer::setTempo(double bpm) noexcept {
  if (bpm >= kSeqMinBpm && bpm <= kSeqMaxBpm) bpm_ = bpm;
}

void Sequencer::setPlaying(bool on) noexcept {
  if (on == playing_) return;
  playing_ = on;
  following_ = false;
  primed_ = false;  // the next block aims again
  shift_ = 0.0;
}

void Sequencer::locate(double tick) noexcept {
  const double len = seq_ ? static_cast<double>(seq_->lengthTicks) : static_cast<double>(kSeqMaxTicks);
  pos_ = tick >= 0.0 ? (tick <= len ? tick : len) : 0.0;  // (NaN -> 0)
  shift_ = 0.0;
  primed_ = false;
}

void Sequencer::fire(const SeqNote& n, int offset, double ticksPerFrame, const BlockClock& clk, Sampler& sampler,
                     Synth& synth) noexcept {
  if (n.chan >= kSeqChannels) return;
  const SeqChannel& c = channels_[n.chan];
  if (c.mute || c.kind == SeqChannelKind::None) return;
  const float vel = static_cast<float>(n.vel > 127 ? 127 : n.vel) / 127.0f;
  long long gate = std::llround(static_cast<double>(n.dur) / ticksPerFrame);
  if (gate < 1) gate = 1;
  if (c.kind == SeqChannelKind::Synth) {
    synth.noteOn(n.chan, n.pitch, vel, c.gain, c.pan, offset, gate);
  } else {
    if (c.slot < 0) return;
    const double rate = std::pow(2.0, (static_cast<int>(n.pitch) - static_cast<int>(c.root)) / 12.0);
    // one voice per channel when it chokes (a reused id ends the previous note), else one per note
    const uint32_t id = c.choke ? kSeqVoiceBase + n.chan : kSeqVoiceBase + 0x100u + (voice_++ & 0x00FFFFFFu);
    sampler.playNote(c.slot, id, c.gain * vel, offset, rate, c.oneShot ? -1 : gate, c.pan, clk);
  }
  sinceNote_ = -offset;  // (process() adds the block's frames)
  started_++;
}

void Sequencer::noteNow(int channel, int pitch, float velocity, int64_t gateFrames, const BlockClock& clk, Sampler& sampler,
                        Synth& synth) noexcept {
  if (channel < 0 || channel >= kSeqChannels) return;
  const SeqChannel& c = channels_[channel];
  if (c.kind == SeqChannelKind::None) return;
  const float vel = velocity >= 0.0f ? (velocity <= 1.0f ? velocity : 1.0f) : 0.0f;
  const int p = pitch < 0 ? 0 : (pitch > 127 ? 127 : pitch);
  const int64_t gate = gateFrames > 0 ? gateFrames : 1;
  if (c.kind == SeqChannelKind::Synth) {
    synth.noteOn(channel, p, vel, c.gain, c.pan, 0, gate);
  } else if (c.slot >= 0) {
    const double rate = std::pow(2.0, (p - static_cast<int>(c.root)) / 12.0);
    const uint32_t id = c.choke ? kSeqVoiceBase + static_cast<uint32_t>(channel)
                                : kSeqVoiceBase + 0x100u + (voice_++ & 0x00FFFFFFu);
    sampler.playNote(c.slot, id, c.gain * vel, 0, rate, c.oneShot ? -1 : gate, c.pan, clk);
  }
}

void Sequencer::process(const BeatClock& ref, const BlockClock& clk, int frames, Sampler& sampler, Synth& synth) noexcept {
  if (!playing_ || frames <= 0 || !(clk.sampleRate > 0)) return;
  const bool follow = ref.valid && ref.playing && ref.beatsPerSec > 0 && std::isfinite(ref.beatPos);
  double tpf;  // ticks per frame
  bool reaim = !primed_;
  if (follow) {
    tpf = ref.beatsPerSec * kSeqTicksPerBeat / clk.sampleRate;
    const double bpm = ref.beatsPerSec * 60.0;
    if (bpm >= kSeqMinBpm && bpm <= kSeqMaxBpm) bpm_ = bpm;  // kept when the deck stops
    // in phase with the master's bar: a small error is the servo's, a large one a jump
    const double err = barWrap(ref.beatPos * kSeqTicksPerBeat - (pos_ + shift_));
    if (!following_ || std::fabs(err) > kJumpTicks) reaim = true;
    pos_ += err;
  } else {
    tpf = bpm_ / 60.0 * kSeqTicksPerBeat / clk.sampleRate;
  }
  following_ = follow;
  primed_ = true;
  if (!seq_) {  // nothing to play: the clock still runs
    pos_ += frames * tpf;
    return;
  }
  const double l0 = seq_->loopStart, l1 = seq_->loopEnd;
  if (reaim) {
    wrapIntoLoop();
    // A note that fell in the block of the jump (up to one block before the
    // new position) starts now, unless a note has just been started.
    const double back = sinceNote_ > frames + 64 ? frames * tpf : 0.0;
    const double from = pos_ - back;
    cursor_ = lowerBound(from > l0 ? from : l0);
  } else if (pos_ < l0 - kJumpTicks || pos_ > l1 + kJumpTicks) {
    wrapIntoLoop();
    cursor_ = lowerBound(pos_);
  }
  const std::vector<SeqNote>& notes = seq_->notes;
  int done = 0;
  for (int guard = 0; done < frames && guard < 64; guard++) {
    const int left = frames - done;
    double end = pos_ + left * tpf;
    int seg = left;
    const bool wrap = end >= l1;
    if (wrap) {
      const double toEnd = (l1 - pos_) / tpf;  // frames to the end of the loop region
      seg = toEnd > 0 ? static_cast<int>(std::ceil(toEnd)) : 0;
      if (seg > left) seg = left;
      end = l1;
    }
    while (cursor_ < notes.size() && static_cast<double>(notes[cursor_].tick) < end) {
      const SeqNote& n = notes[cursor_];
      long long off = done + std::llround((static_cast<double>(n.tick) - pos_) / tpf);
      // (after a loop wrap a note on the loop start may belong to the frame just
      // before this segment: rounding to the nearest frame keeps it exact)
      if (off < 0) off = 0;  // behind the block (the master moved forward a little): now
      if (off > frames - 1) off = frames - 1;
      fire(n, static_cast<int>(off), tpf, clk, sampler, synth);
      cursor_++;
    }
    if (wrap) {
      const double over = seg * tpf - (l1 - pos_);  // ticks past the loop end at the segment's last frame
      pos_ = l0 + (over > 0 ? over : 0.0);
      shift_ = barWrap(shift_ + (l1 - l0));
      cursor_ = lowerBound(l0);
      done += seg;
    } else {
      pos_ = end;
      done += seg;
    }
  }
  sinceNote_ += frames;
  if (sinceNote_ > (1 << 30)) sinceNote_ = 1 << 30;
}

}  // namespace om
