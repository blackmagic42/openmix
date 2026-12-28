// What OpenMix remembers: the tempo, grid, key, hot cues and little waveform of
// every track, the playlists and the history (owner: app).
//
// The file is a JOURNAL: one line of JSON per change, the last line of a key
// wins. Saving a hot cue appends a few hundred bytes from the saver's thread
// instead of writing the whole library again, and a crash can only lose the
// line being written. The file is made compact again when it opens.
//
// The facts of a track are immutable once stored: a worker can keep them while
// the interface replaces them.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "model/client.h"
#include "model/keys.h"
#include "om/media.h"
#include "sys/sys.h"
#include "sys/tasks.h"

namespace omapp {

constexpr int kAnalysisVersion = 13;  // a tempo found by an older analysis is worked out again

struct Known {
  int version = 0;   // of the analysis of the tempo, 0 = not done
  double bpm = 0;    // 0 = none
  double beatOffset = om::kNaN;
  std::string beats;  // packed, see packBeats
  std::optional<int> barAnchorAuto;
  std::optional<int> barAnchor;       // by hand
  std::optional<double> gridShift;    // by hand
  bool manual = false, manualBpm = false, manualOffset = false;
  bool rekordbox = false, aligned = false;  // grid of another program, set on the sound or not yet
  double duration = 0;
  int musicKey = kNoKey;
  bool keyFailed = false;
  std::array<double, 10> hotCues;  // NaN = empty
  std::string preview;             // 5 bytes per column: height above, height below, r, g, b
  bool quickPreview = false;       // a placeholder, the real one is still to be made
  double seen = 0;                 // ms, SoundCloud: last time it was listed

  Known() { hotCues.fill(om::kNaN); }
  bool hasTempo() const { return version >= 2 && bpm > 0; }
  bool fresh() const { return version >= kAnalysisVersion && bpm > 0; }
  bool hasCues() const;
  bool handGrid() const { return manual || manualBpm || manualOffset || gridShift || barAnchor; }
  bool keepsGrid() const { return (handGrid() || rekordbox) && bpm > 0; }
};
using KnownPtr = std::shared_ptr<const Known>;

// Beats in 1/100000 s, as differences of differences: about one byte per beat.
std::string packBeats(const std::vector<double>& seconds);
std::vector<double> unpackBeats(std::string_view packed);
std::string base64(std::string_view bytes);
std::string unbase64(std::string_view text);

// The grid to give to a deck; empty when the tempo is not known.
om::BeatGrid gridOf(const Known& k);

// `over` wins, but a grid made by hand and the hot cues are never lost.
Known merged(const Known& base, const Known& over);

struct Track {
  enum class Kind : uint8_t {
    File, SoundCloud,  // can be played
    Up, Folder, Root, SoundCloudRoot, PlaylistsRoot, HistoryRoot, Playlist, ScAccount, ScPlaylist, ScLikes
  };
  Kind kind = Kind::File;
  std::string key;     // of what is known of it
  std::string name;    // "Artist - Title"
  std::string path;
  uint64_t size = 0;
  double modified = 0;
  double addedAt = 0;  // ms, in a playlist
  double playedAt = 0; // ms, in the history
  // What the list it comes from says, until it is analysed.
  double bpm = 0, duration = 0;
  int musicKey = kNoKey;

  std::string scId, account, artwork, waveform, url;
  bool snippet = false, drm = false;
  int count = -1;      // tracks of a playlist

  // Made by finish().
  std::string title, artist, lower, order;

  bool playable() const { return kind == Kind::File || kind == Kind::SoundCloud; }
};
using TrackPtr = std::shared_ptr<Track>;
using Moves = std::vector<std::pair<TrackPtr, TrackPtr>>;  // each track, and what it became
TrackPtr finish(Track t);
TrackPtr trackOf(const sys::Entry& file);  // an audio file of the disk
// A track as the journal and the session write it down.
Json trackJson(const Track& t);
TrackPtr trackOfJson(const Json& j);  // null when it names nothing
bool isAudio(const std::string& path);

enum class Column : uint8_t { None, Title, Artist, Bpm, Key, Duration, Added };
struct Sort {
  Column by = Column::None;
  bool descending = false;
  bool operator==(const Sort&) const = default;
};
std::string sortName(Column c);
Column sortColumn(std::string_view name);

struct Playlist {
  std::string id, name;
  std::vector<TrackPtr> tracks;
  Sort sort{Column::Added, false};
};

// Result of an analysis: of a deck ("file.done") or of the library.
struct Analysis {
  bool tempo = false;  // looked for
  double bpm = 0, beatOffset = om::kNaN;
  std::vector<double> beats;
  int barAnchor = 0;
  bool key = false;
  int musicKey = kNoKey;
  double duration = 0;
  std::string preview;
};
Analysis parseAnalysis(const Json& j);  // {tempo, key, duration, preview}

class Library {
 public:
  Library(MainQueue& main, Workers& workers, Saver& saver) : main_(main), workers_(workers), saver_(saver) {}

  // Reads the journal of this folder; before the interface starts, any thread.
  void open(const std::string& folder);
  // Takes a copy of what the Electron version knows (its file is only read), in the background.
  void importElectron(const std::string& cacheFile, std::function<void(int tracks, const std::string& musicFolder)> done);

  bool readOnly() const { return readOnly_; }  // the file is there but cannot be read: nothing is written
  // What open() found wrong with the file, to be said once.
  struct Issue {
    enum Kind : uint8_t { None, Restored, Repaired, Lost } kind = None;  // from the backup, lines missing, nothing left
    std::string aside;                                                  // the damaged file, kept under this name
    double date = 0;                                                    // of the backup
  };
  const Issue& issue() const { return issue_; }
  bool empty() const { return known_.empty() && playlists.empty() && history.empty(); }
  size_t size() const { return known_.size(); }
  uint64_t revision() const { return revision_; }  // changes with every fact

  KnownPtr known(const std::string& key) const;
  // Copies, changes, stores.
  void edit(const std::string& key, const std::function<void(Known&)>& change);
  void forget(const std::string& key);
  // The files moved: their facts, playlists and history follow.
  void relocate(const Moves& files);
  // Forgets the files that are gone. What was done by hand stays, and a folder that is not there says nothing.
  struct Pruned {
    int removed = 0, kept = 0, unknown = 0;
  };
  void pruneMissing(std::function<void(const Pruned&)> done);
  void store(const std::string& key, const Analysis& a, bool snippet = false);

  // Facts to show, from the analysis or else from the list the track comes from.
  double bpmOf(const Track& t) const;
  double durationOf(const Track& t) const;
  int keyOf(const Track& t) const;

  // ---- playlists. Change them here, then save(p).
  std::vector<std::shared_ptr<Playlist>> playlists;
  std::shared_ptr<Playlist> playlist(const std::string& id) const;
  std::shared_ptr<Playlist> addPlaylist(const std::string& name);
  void removePlaylist(const std::string& id);
  void save(const Playlist& p);
  bool add(Playlist& p, const Track& t);  // false when it is already there

  // ---- history, newest first
  std::vector<TrackPtr> history;
  void played(const Track& t);
  void removeFromHistory(const std::string& key);
  void clearHistory();

  // Order of a list; the navigation rows stay on top, unknown values go last.
  void sort(std::vector<TrackPtr>& rows, Sort s) const;

  std::string bpmRange = "85-170";  // of the analysis: "lo-hi" or "auto"

 private:
  using Map = std::unordered_map<std::string, KnownPtr>;
  struct Lines {
    size_t good = 0, bad = 0;
  };
  Lines read(const std::string& text);
  bool readLine(std::string_view line);
  void put(const std::string& line);
  void rewrite(bool backupToo);

  MainQueue& main_;
  Workers& workers_;
  Saver& saver_;
  std::string path_;
  Map known_;
  uint64_t revision_ = 1;
  size_t lines_ = 0;  // of the journal
  bool readOnly_ = false;
  Issue issue_;
};

// Reads the members of a JSON object one at a time, so that a file of a hundred
// megabytes never becomes a tree in memory. False when the text is damaged.
bool eachMember(std::string_view json, const std::function<void(const std::string& key, std::string_view value)>& member);

}  // namespace omapp
