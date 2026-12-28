// What the MIDI map does to the application: transport, platters, browser,
// controller FX and the validated Pioneer feedback protocol.
#pragma once

#include <array>
#include <string_view>

#include "control/midi.h"
#include "view/app.h"

namespace omapp {

// Shared by MIDI and gamepad nudges: the clean tempo and sync flag come back
// together, then every follower adopts the alignment chosen by the DJ.
class TempoBends {
 public:
  explicit TempoBends(App& app) : app_(app) {}
  void begin(int deck, bool suspendSync);
  void set(int deck, double tempo);
  void rebase(int deck, double tempo);  // the tempo it will come back to
  void release(int deck);
  void releaseAll();
  bool active(int deck) const;
  bool any() const;
  double base(int deck) const;

 private:
  struct Bend {
    bool active = false, synced = false;
    double tempo = 1, correction = 1;  // correction: of the sync, kept as it was
  };
  App& app_;
  std::array<Bend, kDecks> bends_{};
};

class MidiDeck : public MidiActions {
 public:
  MidiDeck(App& app, MidiManager& midi, TempoBends& bends);
  void midiPress(std::string_view action, int deck, bool on) override;
  void midiAbsolute(std::string_view action, int deck, double value) override;
  void midiRelative(std::string_view action, int deck, int delta, int cc) override;

  void time(double now) { now_ = now; }  // before dispatching messages stamped with the same clock
  void update(double now);
  void stop(double now);
  bool animated() const;

 private:
  struct Scratch {
    bool active = false, implicit = false, wasPlaying = false, audible = false;
    double pos = 0, target = 0, frameAt = 0, releaseAt = -1, lastBendAt = 0;
  };
  struct Coast {
    bool active = false;
    double last = 0, until = 0;
    int count = 0, sum = 0;
  };
  struct TempoPosition {
    bool valid = false;
    double value = 1, at = -1000;
  };
  struct FxState {
    bool valid = false, master = false;
    int unit = 0;
    om::FxType type = om::FxType::Echo;
    double beats = 0.5, level = 0;
  };

  void beginScratch(int deck, bool implicit, double now);
  void releaseScratch(int deck, double now);
  void releaseSideBend(int deck);
  void setFxTarget(int deck);
  FxState currentFx() const;
  void fxOff();
  void fxOnTarget(const FxState& source);
  void fxToggle();
  void fxCycleType(int direction);
  bool masterFxBeatsStep(int direction);
  void beatFlash(int note, bool ok, double now);
  void updateBeatFlash(double now);
  void ledTick(double now);
  void fxLedTick(double now);
  int fxUnit() const;
  static int hardwarePad(PadMode mode, int pad);

  App& app_;
  MidiManager& midi_;
  TempoBends& bends_;
  std::array<Scratch, kDecks> scratches_{};
  std::array<Coast, kDecks> coasts_{};
  std::array<TempoPosition, kDecks> tempoPrevious_{};
  std::array<double, kDecks> tempoHintAt_{};
  std::array<double, kDecks> bendUntil_{};
  std::array<bool, kDecks> touchHeld_{};
  bool shift_ = false;
  int fxTarget_ = -1;  // -1 = active deck, -2 = master
  int fxSide_ = 0;
  std::array<int, 2> fxSlotNote_{71, 71};

  double now_ = 0;
  double nextLeds_ = 0, nextFxLeds_ = 0;
  int fxLedAddress_ = -1, fxLedValue_ = -1;
  double fxLedSentAt_ = -1000;
  int flashNote_ = -1, flashStep_ = 0;
  bool flashGood_ = false;
  double nextFlash_ = 0;
};

}  // namespace omapp
