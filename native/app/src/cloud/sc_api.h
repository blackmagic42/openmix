// SoundCloud v2. Blocking calls, for workers only. No interface state here.
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "model/client.h"
#include "sys/http.h"

namespace omapp {

struct ScTrack {
  std::string id, name, artist, artistUrl, permalink, artwork, waveform, policy;
  double duration = 0, fullDuration = 0, addedAt = 0;  // seconds, seconds, ms
  bool drm = false, snipped = false, blocked = false, streamable = true;
};

struct ScPlaylist {
  std::string name, permalink;
  int count = -1;
  bool likes = false;
};

struct ScResult {
  std::string error;  // stable code, translated by the caller
  int status = 0;
  bool expired = false;  // only a 401 from /me without a client_id
  bool ok() const { return error.empty(); }
};

struct ScList : ScResult {
  std::string title, username, userId;
  std::vector<ScPlaylist> playlists;
  std::vector<ScTrack> tracks;
  bool folders = false;
};

struct ScRights {
  bool full = false, sub = false, priv = false;
};

struct ScAudio : ScResult {
  ScRights rights;
  std::string bytes;
};

// A snapshot for one request. An empty token always means anonymous.
struct ScRequest {
  std::string token;
  sys::CancelFlag cancel;
};

class ScApi {
 public:
  using Fetch = std::function<sys::WebAnswer(const sys::WebRequest&)>;
  using Progress = std::function<void(double)>;
  using Wait = std::function<void(int milliseconds, const sys::CancelFlag&)>;

  explicit ScApi(Fetch transport = sys::fetch, Wait delay = {});
  void setClientId(const std::string& value);
  std::string clientId() const;

  // ---- catalogue and accounts ----
  ScList me(const ScRequest& request);
  ScList playlists(const ScRequest& request);
  ScList likes(const ScRequest& request);
  ScList resolve(const std::string& url, const ScRequest& request);
  ScList search(const std::string& query, const ScRequest& request);

  // ---- playback and published previews ----
  ScAudio download(const std::string& id, const ScRequest& request, Progress progress = {});
  std::vector<double> waveform(const std::string& url, const sys::CancelFlag& cancel);
  sys::WebAnswer artwork(const std::string& url, const sys::CancelFlag& cancel);

  static bool isLink(std::string_view url);
  static bool isCdn(std::string_view url);
  static ScTrack simplify(const Json& track);
  // The fMP4 initialization segment comes before all media segments.
  static std::vector<std::string> hlsParts(std::string_view playlist, const std::string& base);

 private:
  struct Failure;
  std::string ensureClientId(const ScRequest& request, const std::string& rejected = {});
  bool tokenReallyDead(const ScRequest& request);
  Json getJson(const std::string& url, const ScRequest& request, bool keepToken = false);
  std::vector<ScTrack> hydrate(const std::vector<Json>& entries, const std::string& cid, const ScRequest& request);
  void attempt(ScResult& result, const ScRequest& request, bool optionalId,
               const std::function<void(const std::string&)>& work);
  std::string binary(const std::string& url, const sys::CancelFlag& cancel, size_t limit, const Progress& progress);

  Fetch fetch_;
  Wait wait_;
  mutable std::mutex clientMutex_;
  std::mutex discoveryMutex_, probeMutex_;
  std::string clientId_, probeToken_;
  std::chrono::steady_clock::time_point probeAt_{};
  bool probeDead_ = false;
};

}  // namespace omapp
