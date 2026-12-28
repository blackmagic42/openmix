// The position the DJ sees, predicted between a gesture and the engine's
// answer (owner: app). Port of src/js/native-engine/transport.js.
//
// The engine lives in this process: its snapshots are read at every frame and
// both sides use one clock, so all this model has to hide is the few
// milliseconds a command takes to reach the audio thread and to be heard.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>

namespace omapp {

class TransportModel {
 public:
  struct Piece {
    double pos = 0;   // track seconds at t
    double t = 0;     // engine clock
    double rate = 0;  // track seconds per second
    double at(double now) const { return pos + (now - t) * rate; }
  };

  double value(double now) const { return shown(now).at(now) + correction(now); }
  double rate(double now) const { return shown(now).rate; }

  void jumpStopped(double pos, double now) { jumpMoving(pos, now, 0); }
  void jumpMoving(double pos, double now, double rate) { set({pos, now, rate}, -kInf); }
  // Play: still where it is until the engine says when the sound is heard.
  void holdThenMove(double pos, double now, double rate) {
    set({pos, now, rate}, kInf);
    prev_ = Piece{pos, now, 0};
  }
  // Pause: the sound already given to the card is still heard until `stopAt`.
  void moveThenStop(double now, double stopAt) {
    const Piece p = shownNow(now);
    const double at = std::max(now, stopAt);
    set({p.at(at), at, 0}, at);
    prev_ = p;
  }
  void setRate(double now, double r) {
    if (prev_ && now < anchorT_) {
      if (anchorT_ == kInf) {
        cur_.rate = r;
      } else if (prev_->rate != 0) {
        const Piece p = shownNow(now);
        prev_ = Piece{p.pos, now, r};
        if (cur_.rate == 0) {
          cur_.pos = prev_->at(anchorT_);
          cur_.t = anchorT_;
        }
        slewD_ = 0;
      }
      return;
    }
    const Piece p = shownNow(now);
    if (p.rate == 0) return;
    cur_ = {p.pos, now, r};
    prev_.reset();
    slewD_ = 0;
  }
  void reanchor(double now, double pos) { set({pos, now, shown(now).rate}, -kInf); }

  // What the engine says: the segment, when it starts to be heard, and where
  // the sound is. A tiny difference is absorbed over 100 ms, never jumped.
  struct Fresh {
    uint32_t seg = 0;
    double anchorT = 0;
    double t = 0;
    double pos = 0;
    double rate = 0;
  };
  template <class Wrap>
  void adopt(const Fresh& f, double now, Wrap&& wrap) {
    const double before = wrap(value(now));
    if (!seg_ || *seg_ != f.seg) {
      prev_ = now < f.anchorT ? std::optional<Piece>(shownNow(now)) : std::nullopt;
    }
    cur_ = {f.pos, f.t, f.rate};
    anchorT_ = f.anchorT;
    seg_ = f.seg;
    slewD_ = 0;
    const double diff = before - wrap(value(now));
    if (diff != 0 && std::fabs(diff) < kSnap) {
      slewD_ = diff;
      slewT0_ = now;
    }
  }
  bool sameSegment(uint32_t seg) const { return seg_ && *seg_ == seg; }

 private:
  static constexpr double kInf = std::numeric_limits<double>::infinity();
  static constexpr double kSlew = 0.1;    // s
  static constexpr double kSnap = 0.003;  // s

  const Piece& shown(double now) const { return prev_ && now < anchorT_ ? *prev_ : cur_; }
  double correction(double now) const {
    if (slewD_ == 0) return 0;
    const double k = 1 - (now - slewT0_) / kSlew;
    return k <= 0 ? 0 : slewD_ * std::min(1.0, k);
  }
  Piece shownNow(double now) const { return {value(now), now, shown(now).rate}; }
  void set(const Piece& p, double anchorT) {
    cur_ = p;
    anchorT_ = anchorT;
    prev_.reset();
    seg_.reset();
    slewD_ = 0;
  }

  std::optional<Piece> prev_;  // heard until anchorT_
  Piece cur_;
  double anchorT_ = -kInf;
  std::optional<uint32_t> seg_;
  double slewD_ = 0;
  double slewT0_ = 0;
};

// A group of fields the DJ just changed: the snapshots older than the command
// are ignored for it, so that a button never flickers back.
struct Gate {
  uint32_t seq = 0;
  double staleAt = 0;
  void mark(uint32_t s, double now) {
    seq = std::max(seq, s);
    staleAt = std::max(staleAt, now + 1);
  }
  // Open again once the engine applied the command, or after 1 s if it never did.
  bool open(uint32_t ack, double now) const { return ack >= seq || now > staleAt; }
};

}  // namespace omapp
