// Analysis of an audio file on its own, without an engine or a deck (owner:
// host): its length, its tempo and beat grid, its key, and the little coloured
// waveform the library shows. One pass over the file, which never stays in
// memory. The library analyses its tracks this way in the background.
//
// The decoders and the analysis are the ones of a load on a deck
// (src/core/track_loader.*). A file recorded at a usual rate is analysed at
// that rate: only the playback needs the rate of the sound card, and the
// conversion would be the longest part of the work.
//
// Takes a good part of a second per track: worker threads only, several files
// at a time if wanted. OpenMix runs it in a helper process below normal
// priority (engine-host.js --analyse). SPEC.md §7.6.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "om/analysis.h"
#include "om/shadow.h"
#include "om/waveform.h"

namespace om {

// One column of the little waveform.
struct PreviewColumn {
  float top = 0, bottom = 0;    // highest and lowest sample (-1..1, 0 included)
  uint8_t r = 0, g = 0, b = 0;  // share of the low, mid and high bands, the strongest at 255
};

// The whole track in `count` columns (library.js previewFromPeaks).
std::vector<PreviewColumn> previewColumns(const WaveformEnvelope& wave, const BandPeaks& bands, int count);

struct FileAnalysisRequest {
  std::string path;       // UTF-8
  int columns = 0;        // columns of the little waveform, 0 = not wanted
  bool tempo = true, key = true;
  TempoRange range;
  double maxSeconds = 0;  // a longer track is only measured (tooLong), 0 = no limit
};
// Parses {"path", "columns", "tempo", "key", "range":[lo, hi], "maxSeconds"}.
bool parseFileAnalysis(std::string_view text, FileAnalysisRequest& out, std::string* err);

struct FileAnalysis {
  DecodeError error = DecodeError::None;
  std::string message;
  bool tooLong = false;   // longer than maxSeconds: nothing but its format is known
  double duration = 0;    // s, on the timeline of the decks
  int sampleRate = 0, channels = 0, bits = 0;  // of the file
  std::vector<PreviewColumn> preview;
  TempoResult tempo;
  KeyResult key;

  bool ok() const noexcept { return error == DecodeError::None && !tooLong; }
};

// A raised `cancel` ends it early (Cancelled).
FileAnalysis analyseFile(const FileAnalysisRequest& request, const std::atomic<bool>* cancel = nullptr);

// {"ok":true, duration, sampleRate, channels, bits, preview, tempo, key} with
// preview {top:[...], bottom:[...], color:[0xRRGGBB...]}, each null when it was
// not wanted or not found; {"ok":false, error, message, duration} otherwise
// (error "tooLong", or the name of the DecodeError).
std::string fileAnalysisJson(const FileAnalysis& a);

}  // namespace om
