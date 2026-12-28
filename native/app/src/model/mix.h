// The mix as the DJ sees it: four decks, the mixer, the effects and the sync,
// mirrored from the engine (owner: app). Port of the renderer proxies
// (src/js/native-engine/*.js) without all they needed to cross processes.
//
// A gesture changes the mirror at once and sends the command; the snapshots
// that are older than the command are ignored for the fields it touched (see
// Gate), so the picture answers immediately and never flickers back. What the
// engine decides alone (loops, sync, master election, ends) is adopted from
// its state at every frame.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "gfx/gfx.h"
#include "model/client.h"
#include "model/keys.h"
#include "model/transport.h"
#include "om/grid.h"
#include "sys/tasks.h"

namespace omapp {

constexpr int kDecks = om::kNumDecks;
constexpr int kHotCues = 10;  // pads A to J
constexpr int kSampleSlots = 128;
constexpr double kNone = om::kNaN;
inline bool isSet(double v) { return om::isSet(v); }

class Mix;

// A track to put on a deck. The functions are called on the interface thread.
struct LoadRequest {
  std::string path;
  om::BeatGrid grid;                 // what is already known of its beats
  bool tempo = false, key = false;   // to work out while it loads
  double lo = 85, hi = 170;          // BPM range of that analysis
  std::vector<double> imported;      // beats of another program, to align on the sound
  std::function<void()> opened;      // the deck holds it: it can play while the rest arrives
  std::function<void()> waveReady;
  std::function<void()> slow;        // the drive has not answered yet (once)
  std::function<void(const Json& done)> analysed;  // "file.done"
  // Before `opened`: the deck kept what it had. After: what was read stays.
  std::function<void(const std::string& error, const std::string& message)> failed;
};

struct StemsRequest {
  std::string paths[4];  // vocals, drums, bass, other
  std::function<void()> ready;
  std::function<void(const std::string& error)> failed;
};

class Deck {
 public:
  // ---- what is loaded
  bool loaded = false;
  uint32_t loadId = 0;
  double duration = 0;
  om::BeatGrid grid;
  int musicKey = kNoKey;
  std::array<double, kHotCues> hotCues;  // NaN = empty
  double cuePoint = 0;
  double loopIn = kNone;                 // IN point waiting for its OUT
  std::shared_ptr<const WaveData> wave;

  // ---- state
  bool playing = false;
  bool looping = false;
  double loopStart = 0, loopEnd = 0;
  double loopBeats = kNone;
  double tempo = 1;
  int keyShift = 0;
  bool keylock = false;
  double volume = 0.85, trim = 0, eqLow = 0, eqMid = 0, eqHigh = 0, color = 0;
  bool pfl = false;
  bool synced = false;
  double syncBase = kNone, syncRef = kNone, pllCorr = 0;
  bool stemsReady = false, stemsOn = false;
  std::array<double, om::kNumStems> stemGain{1, 1, 1, 1};
  bool scrubbing = false, spinning = false, rolling = false;
  float peak = 0;
  float pcmReady = 0;
  double endedAt = 0;

  int index() const { return index_; }
  // Heard position at an instant of the engine's clock (negative before the start of the track).
  double positionAt(double t) const;
  double currentTime() const;
  double rateAt(double t) const { return spinning ? 0 : model_.rate(t); }
  bool hasGrid() const { return loaded && grid.hasGrid(); }
  double bpm() const { return grid.bpm; }
  // Tempo chosen, without the correction of the sync.
  double baseTempo() const { return tempo / (1 + (synced ? pllCorr : 0)); }
  double effectiveBpm() const { return grid.bpm * baseTempo(); }
  HeardKey heardKey() const { return omapp::heardKey(loaded ? musicKey : kNoKey, keyShift, keylock, tempo); }

  // ---- transport
  void play();
  void pause();
  void togglePlay() { playing ? pause() : play(); }
  void seek(double t);
  void jumpBy(double by);  // from what is heard when the engine gets it: the beat goes on
  void cue();  // CUE button: back to the point and stop, or set the point here
  void setCuePoint(double t);
  void setTempo(double r, bool nudge = false);  // nudge: a hand on this deck, the followers stay
  void setLoop(double start, double end);
  void exitLoop();
  void setLoopBeats(double beats);  // NaN = a loop made by hand
  void scrubStart();
  void scrubMove(double t);
  void scrubEnd();
  // V.BRAKE and BACKSPIN: a sound over the track, which comes back where it
  // would be had nothing happened.
  void startSpin(om::SpinKind kind);
  void stopSpin();
  void setPadRoll(double beats);  // the current slice again and again; NaN = released

  // ---- sound
  void setVolume(double v);
  void setTrim(double v);
  void setEq(om::EqBand band, double v);
  double eq(om::EqBand band) const { return band == om::EqBand::Low ? eqLow : (band == om::EqBand::Mid ? eqMid : eqHigh); }
  void setColor(double v);
  void setPfl(bool on);
  void setKey(int semitones);
  void setKeylock(bool on);
  void setPadDryHold(double dry);  // NaN = released
  void setStemsOn(bool on);
  void setStemGain(om::Stem s, double v, double tau = 0.01);

  // ---- sync
  void setSynced(bool on);
  void setSyncBase(double base, double ref);
  void clearSyncBase() { setSyncBase(kNone, kNone); }

  // After a change of `grid` (`beats`: the list of beats itself changed).
  void gridChanged(bool beats);

 private:
  friend class Mix;
  Cmd command(const char* name) const;
  uint32_t send(const Cmd& c);
  double wrap(double t) const;
  void attach(uint32_t id, double seconds, const om::BeatGrid& g);
  void clear();
  void jump(double t, uint32_t seq);  // the position changes now, as the engine will do it
  bool adopt(const om_state& st, double now, bool fresh);  // true when the track just ended
  void sendGrid();

  Mix* mix_ = nullptr;
  int index_ = 0;
  TransportModel model_;
  Gate transport_, tempoGate_, loopGate_, syncGate_;
  bool stale_ = true;  // the transport of the mirror was ahead of the engine's
  uint32_t endedSeen_ = 0;
  double spinPos_ = 0, spinT0_ = 0;
  bool spinPlaying_ = false;
  bool gridDirty_ = false, beatsDirty_ = false;
};

// One effect unit: fx0..fx3 of the rack, pad0..pad3, master.
struct FxUnit {
  std::string unit;
  om::FxType type = om::FxType::Echo;
  bool enabled = false;
  double level = 0;
  double beats = 0.5;
};

class Mix {
 public:
  Mix(MainQueue& main, Workers& workers);
  ~Mix() { stop(); }
  Mix(const Mix&) = delete;
  Mix& operator=(const Mix&) = delete;

  EngineClient client;
  std::array<Deck, kDecks> decks;

  // ---- mixer
  double masterVolume = 0.9, masterFilter = 0, crossfader = 0.5;
  std::array<om::XfSide, kDecks> sides{om::XfSide::A, om::XfSide::B, om::XfSide::A, om::XfSide::B};
  om::ColorType colorType = om::ColorType::Filter;
  bool colorOn = true;
  int masterIdx = -1;      // chosen with MASTER
  int autoMasterIdx = -1;  // elected by the engine
  std::array<FxUnit, om::kNumFxUnits> fx;
  FxUnit masterFx;
  bool fxAssign[om::kNumFxUnits][kDecks];
  double gridOffset = 0;  // s, latency chosen by the DJ for every grid
  bool keylockPrecision = false;

  // Called for what the mix does not handle itself; interface thread.
  std::function<void(int deck)> onEnded;
  std::function<void(const std::string& name, const Json& event)> onEvent;
  std::function<void(const std::shared_ptr<const WaveData>&)> prepareWave;  // any thread

  bool start(const om::EngineOptions& options, std::function<void()> wake, std::string* err);
  void stop();
  // Events, newest snapshot, adoption: before every picture and every gesture.
  void update();
  // Sends what the gesture changed.
  void flush();
  double now() const { return client.now(); }
  const om_state& state() const { return client.state(); }

  void setMasterVolume(double v);
  void setMasterFilter(double v);
  void setCrossfader(double x);
  void setSide(int deck, om::XfSide side);
  void setColorType(om::ColorType t);
  void setColorOn(bool on);
  void setGridOffset(double sec);
  void setKeylockPrecision(bool on);

  void setFx(FxUnit& u, om::FxType type);
  void setFxOn(FxUnit& u, bool on);
  void setFxLevel(FxUnit& u, double level);
  void setFxBeats(FxUnit& u, double beats);
  // The rack's routing changed: the live matrix, then the sends of the units.
  void updateFxSends();
  struct PadPreset {
    om::FxType type;
    double beats;
    double level;
  };
  void setPadFx(int deck, const PadPreset* preset);

  // ---- sync
  int master() const { return masterIdx >= 0 ? masterIdx : autoMasterIdx; }
  void toggleMaster(int deck);
  // The deck a sync would follow; -1 without one.
  int referenceDeck(int exclude) const;
  bool sync(int deck);
  void snapToRef(int deck, double maxErr = 0.06);
  void reanchorSync(int deck);
  // Hands on the records (bends 0-3, platters 4-7, mouse 8): the sync waits for the last one.
  void setJogHold(int hand, bool on);
  // `deck` was moved by hand: its new place is kept, and nobody else moves.
  void movedByHand(int deck);

  // ---- tracks
  uint32_t load(int deck, LoadRequest request);
  bool loading(int deck) const { return opening_[static_cast<size_t>(deck)] != 0; }
  void cancelLoad(int deck);
  void unload(int deck);
  void loadStems(int deck, StemsRequest request);

  // ---- samples: a pad hit before the sound is there starts it when it comes
  void loadSample(int slot, const std::string& path, std::function<void(const std::string& error)> done);
  void clearSample(int slot);
  uint32_t playSample(int slot, double gain);
  void stopSample(uint32_t voice);

  uint32_t newLoadId() { return nextLoadId_++; }

 private:
  friend class Deck;
  // A file being read by the engine, until its analysis is done.
  struct Load {
    int deck = 0;
    LoadRequest request;
    double deadline = 0;
    bool slow = false;      // already told
    bool opened = false;    // the deck holds it
    bool complete = false;  // all its sound is in memory
    bool analysed = false;  // nothing more will come from the engine
  };
  struct StemsLoad {
    int deck = 0;
    uint32_t track = 0;
    std::array<uint32_t, 3> ids{0, 0, 0};
    std::array<bool, 3> done{false, false, false};
    StemsRequest request;
    double deadline = 0;
  };
  struct SampleLoad {
    uint32_t loadId = 0;  // 0 = nothing being read
    double deadline = 0;
    std::function<void(const std::string& error)> done;
  };
  void event(const std::string& name, const Json& e);
  void fileOpen(uint32_t loadId, const Json& e);
  void fileWave(uint32_t loadId);
  void fileError(uint32_t loadId, const std::string& error, const std::string& message);
  void stemDone(StemsLoad& s, uint32_t loadId);
  bool readFile(const Json& request, uint32_t loadId);
  void abort(uint32_t loadId);
  void dropStems(int deck);
  void checkDeadlines(double now);
  double leadEstimate() const;

  MainQueue& main_;
  Workers& workers_;
  std::map<uint32_t, Load> files_;             // by loadId
  std::array<uint32_t, kDecks> opening_{};     // the file a deck waits for, 0 = none
  std::array<std::unique_ptr<StemsLoad>, kDecks> stems_;
  std::array<SampleLoad, kSampleSlots> samples_;
  uint32_t nextLoadId_ = 1;
  uint32_t nextVoice_ = 0;
  Gate masterGate_;
  unsigned hands_ = 0;  // on the records (setJogHold)
  double lead_ = 0.03;  // how far ahead of the ear the engine renders
  uint64_t seenBlock_ = 0;
};

// Beat duration ratio that brings `deck` to the tempo of `master`, folded by octaves (engine.js syncRatio).
double syncRatio(const Deck& deck, const Deck& master, double gridOffset);

}  // namespace omapp
