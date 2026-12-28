#include "om_test.h"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "cloud/sc_api.h"
#include "cloud/sc_cache.h"
#include "sys/sys.h"

namespace omapp {
namespace {

constexpr char kClient[] = "0123456789abcdefghijklmnopqrstuv";
constexpr char kRenewed[] = "abcdefghijklmnopqrstuvwxyz123456";

sys::WebAnswer reply(int status, std::string body = {}) {
  sys::WebAnswer answer;
  answer.status = status;
  answer.body = std::move(body);
  return answer;
}

bool authorized(const sys::WebRequest& request) {
  return std::any_of(request.headers.begin(), request.headers.end(), [](const auto& field) {
    return field.first == "Authorization" && field.second == "OAuth test-session";
  });
}

struct Folder {
  std::filesystem::path path;
  std::string name;

  Folder() {
    std::random_device random;
    path = std::filesystem::temp_directory_path() / ("openmix-sc-test-" + std::to_string(random()) + "-" + std::to_string(random()));
    OM_CHECK(std::filesystem::create_directory(path));
    const auto utf = path.u8string();
    name.assign(reinterpret_cast<const char*>(utf.data()), utf.size());
  }
  ~Folder() {
    std::error_code error;
    std::filesystem::remove_all(path, error);
  }
  Folder(const Folder&) = delete;
  Folder& operator=(const Folder&) = delete;
};

ScAudio sample(ScRights rights) {
  ScAudio audio;
  audio.rights = rights;
  audio.bytes.assign(4096, 'x');
  return audio;
}

// ---- Catalogue ----

OM_TEST(sc_track_fields_and_drm) {
  Json data;
  std::string error;
  const std::string source = R"({"id":123,"title":"Set","user":{"username":"DJ"},"duration":30000,"full_duration":182500,
    "artwork_url":"https://i1.sndcdn.com/art-large.jpg","media":{"transcodings":[{"format":{"protocol":"encrypted-hls"}}]}})";
  OM_CHECK(om::json::parse(source, data, &error));
  const auto track = ScApi::simplify(data);
  OM_CHECK(track.id == "123" && track.name == "DJ - Set");
  OM_CHECK(track.drm && track.duration == 30 && track.fullDuration == 182.5);
  OM_CHECK(track.artwork == "https://i1.sndcdn.com/art-t500x500.jpg");
  OM_CHECK(ScApi::isLink("https://on.soundcloud.com/abc"));
  OM_CHECK(!ScApi::isLink("https://soundcloud.com.example.org/test"));
  OM_CHECK(!ScApi::isCdn("https://i1.sndcdn.com@example.org/a"));
  OM_CHECK(!ScApi::isCdn("http://i1.sndcdn.com/a"));
  OM_CHECK(ScApi::isCdn("https://playback.media-streaming.soundcloud.cloud/a/playlist.m3u8"));
  OM_CHECK(!ScApi::isCdn("https://soundcloud.cloud.example.org/a"));
  OM_CHECK(!ScApi::isCdn("https://notsoundcloud.cloud/a"));
}

OM_TEST(sc_anonymous_search_and_rate_limit) {
  int calls = 0;
  bool anonymous = true;
  std::vector<int> waits;
  ScApi service([&](const sys::WebRequest& request) {
    anonymous = anonymous && !authorized(request) && request.headers.size() == 1;
    ++calls;
    if (calls < 3) return reply(429);
    return reply(200, R"({"collection":[{"id":1,"policy":"BLOCK"},{"id":2,"title":"Track","streamable":false}]})");
  }, [&](int delay, const sys::CancelFlag&) { waits.push_back(delay); });
  service.setClientId(kClient);
  const auto result = service.search("test", {});
  OM_CHECK(result.ok() && anonymous && calls == 3);
  OM_CHECK(waits.size() == 2 && waits[0] == 1200 && waits[1] == 2400);
  OM_CHECK(result.tracks.size() == 1 && result.tracks.front().id == "2");
}

OM_TEST(sc_client_renewal_after_forbidden) {
  std::vector<std::string> urls;
  ScApi service([&](const sys::WebRequest& request) {
    urls.push_back(request.url);
    if (request.url == "https://soundcloud.com") return reply(200, R"(<script src="https://a.sndcdn.com/app.js"></script>)");
    if (request.url == "https://a.sndcdn.com/app.js") return reply(200, std::string("client_id:\"") + kRenewed + "\"");
    if (request.url.ends_with(kRenewed)) return reply(200, R"({"id":5,"username":"Five"})");
    return reply(403);
  });
  service.setClientId(kClient);
  const auto result = service.me({"test-session", {}});
  OM_CHECK(result.ok() && !result.expired && result.userId == "5");
  OM_CHECK(urls.size() == 4 && service.clientId() == kRenewed);
}

OM_TEST(sc_only_bare_me_confirms_expiry) {
  int probes = 0;
  bool headers = true;
  ScApi service([&](const sys::WebRequest& request) {
    headers = headers && authorized(request) && request.redirects == 0;
    if (request.url == "https://api-v2.soundcloud.com/me") ++probes;
    return reply(401);
  });
  service.setClientId(kClient);
  const ScRequest session{"test-session", {}};
  const auto first = service.me(session);
  const auto second = service.me(session);
  OM_CHECK(first.expired && second.expired && probes == 1 && headers);
}

OM_TEST(sc_playlist_hydration_preserves_order) {
  int batches = 0;
  ScApi service([&](const sys::WebRequest& request) {
    if (request.url.find("/resolve?") != std::string::npos) {
      std::string body = R"({"kind":"playlist","tracks":[)";
      for (int i = 1; i <= 31; ++i) body += "{\"id\":" + std::to_string(i) + "},";
      return reply(200, body + R"({"id":32,"title":"Last"}]})");
    }
    ++batches;
    return batches == 1 ? reply(200, R"([{"id":2,"title":"Two"},{"id":1,"title":"One"}])") : reply(200, R"([{"id":31,"title":"Next"}])");
  });
  service.setClientId(kClient);
  const auto result = service.resolve("https://soundcloud.com/user/sets/test", {});
  OM_CHECK(result.ok() && batches == 2 && result.tracks.size() == 4);
  OM_CHECK(result.tracks[0].id == "1" && result.tracks[1].id == "2");
  OM_CHECK(result.tracks[2].id == "31" && result.tracks[3].id == "32");
}

OM_TEST(sc_likes_use_membership_date) {
  ScApi service([](const sys::WebRequest& request) {
    if (request.url.find("/me?") != std::string::npos) return reply(200, R"({"id":5})");
    return reply(200, R"({"collection":[{"created_at":"2024-01-01T01:00:00+01:00","track":{"id":4,"title":"A"}}]})");
  });
  service.setClientId(kClient);
  const auto result = service.likes({"test-session", {}});
  OM_CHECK(result.ok() && result.tracks.size() == 1);
  OM_CHECK_NEAR(result.tracks[0].addedAt, 1704067200000.0, 0.1);
}

// ---- HLS and published waveform ----

OM_TEST(sc_hls_initialization_and_relative_paths) {
  const std::string base = "https://cf.sndcdn.com/a/b/list.m3u8?q=1";
  const auto parts = ScApi::hlsParts("#EXTM3U\r\n#EXT-X-MAP:URI=\"init.mp4\"\r\n#EXTINF:5,\r\n../one.m4s\n/two.m4s?x=3\n", base);
  OM_CHECK(parts.size() == 3);
  OM_CHECK(parts[0] == "https://cf.sndcdn.com/a/b/init.mp4");
  OM_CHECK(parts[1] == "https://cf.sndcdn.com/a/one.m4s");
  OM_CHECK(parts[2] == "https://cf.sndcdn.com/two.m4s?x=3");
  OM_CHECK(ScApi::hlsParts("#EXT-X-KEY:METHOD=AES-128\none.m4s", base).empty());
  OM_CHECK(ScApi::hlsParts("https://example.org/one.m4s", base).empty());
  OM_CHECK(ScApi::hlsParts("#EXTM3U\n#EXT-X-ENDLIST", base).empty());
}

OM_TEST(sc_waveform_uses_json) {
  ScApi service([](const sys::WebRequest& request) {
    if (request.url != "https://wave.sndcdn.com/a.json") return reply(404);
    return reply(200, R"({"samples":[1,4,0,9]})");
  });
  const auto samples = service.waveform("https://wave.sndcdn.com/a.png", {});
  OM_CHECK(samples.size() == 4 && samples[1] == 4 && samples[3] == 9);
}

// ---- Playback copies ----

OM_TEST(sc_account_and_stem_names) {
  OM_CHECK(ScCache::tag("abc") == "ba7816bf8f01");
  OM_CHECK(ScCache::stemsHash("abc") == "900150983cd2");
}

OM_TEST(sc_rights_between_two_accounts) {
  Folder folder;
  ScCache cache(folder.name);
  const std::string a = "id:1", b = "id:2";
  const auto priv = cache.store("10", a, a, sample({true, false, true}), {});
  OM_CHECK(priv.found() && cache.find("10", a, a).found());
  OM_CHECK(!cache.find("10", b, b).found());
  OM_CHECK(!cache.find("10", "anonyme", {}).found());
  const auto clip = cache.store("10", b, b, sample({false, false, false}), {});
  OM_CHECK(clip.found() && clip.path != priv.path && !clip.rights.full);
  OM_CHECK(cache.find("10", a, a).path == priv.path);
  OM_CHECK(cache.find("10", b, b).path == clip.path);
  const auto shared = cache.store("11", a, a, sample({true, false, false}), {});
  OM_CHECK(shared.found() && cache.find("11", b, b).path == shared.path);
  cache.forget("1", "First");
  OM_CHECK(!sys::exists(priv.path) && sys::exists(clip.path) && sys::exists(shared.path));
}

OM_TEST(sc_account_connected_again) {
  Folder folder;
  ScCache cache(folder.name);
  cache.forget("1", "First");
  OM_CHECK(!cache.store("12", "id:1", "id:1", sample({true, false, true}), {}).found());
  cache.welcome("1");
  OM_CHECK(cache.store("12", "id:1", "id:1", sample({true, false, true}), {}).found());
  OM_CHECK(cache.find("12", "id:1", "id:1").found());
}

OM_TEST(sc_stems_stay_where_they_are_read) {
  Folder folder;
  ScCache cache(folder.name);
  const auto kept = cache.store("13", "anonyme", {}, sample({true, false, false}), {});
  const auto older = cache.store("14", "anonyme", {}, sample({true, false, false}), {});
  const auto stems = sys::join(folder.name, "stems"), former = sys::join(sys::join(folder.name, "sc-cache"), "stems");
  const auto made = [](const std::string& root, const std::string& name) {
    sys::makeDirs(sys::join(root, name));
    OM_CHECK(sys::writeFile(sys::join(sys::join(root, name), "vocals.wav"), "x"));
  };
  const auto a = ScCache::stemsHash(kept.path), b = ScCache::stemsHash(older.path);
  made(stems, a);
  made(stems, "0123456789ab");  // of a track of the disk
  made(former, b);
  ScCache next(folder.name);
  next.startup();
  OM_CHECK(sys::exists(sys::join(stems, a)) && sys::exists(sys::join(stems, b)) && !sys::exists(sys::join(former, b)));
  next.sweep(true);
  OM_CHECK(!sys::exists(sys::join(stems, a)) && !sys::exists(sys::join(stems, b)));
  OM_CHECK(sys::exists(sys::join(stems, "0123456789ab")));
}

OM_TEST(sc_subscription_ends_with_session) {
  Folder folder;
  ScCache cache(folder.name);
  const auto copy = cache.store("20", "id:1", "id:1", sample({true, true, false}), {});
  OM_CHECK(copy.found());
  OM_CHECK(!cache.find("20", "id:2", "id:2").found());
  ScCache next(folder.name);
  OM_CHECK(!next.find("20", "id:1", "id:1").found());
  next.startup();
  OM_CHECK(!sys::exists(copy.path));
}

OM_TEST(sc_sweep_protects_active_loads_and_recent_copies) {
  Folder folder;
  ScCache cache(folder.name);
  const auto copy = cache.store("30", "anonyme", {}, sample({true, false, false}), {});
  OM_CHECK(copy.found() && cache.usage().tracks == 1);
  cache.sweep(false, 0);
  OM_CHECK(sys::exists(copy.path));
  cache.begin("30");
  cache.begin("30");
  cache.end("30");
  cache.sweep(true);
  OM_CHECK(sys::exists(copy.path));
  cache.end("30");
  const auto result = cache.sweep(true);
  OM_CHECK(result.freed == 4096 && cache.usage().tracks == 0);
}

OM_TEST(sc_startup_repairs_damaged_marks_and_old_copies) {
  Folder folder;
  ScCache cache(folder.name);
  const auto dir = sys::join(folder.name, "sc-cache");
  const auto damaged = cache.store("40", "anonyme", {}, sample({true, false, false}), {});
  const auto old = cache.store("41", "anonyme", {}, sample({true, false, false}), {});
  OM_CHECK(damaged.found() && old.found());
  OM_CHECK(sys::writeFile(sys::join(dir, "40.json"), "{broken"));
  OM_CHECK(sys::writeFile(sys::join(dir, "41.json"), R"({"full":true,"at":1,"bytes":4096})"));
  OM_CHECK(!cache.find("40", "anonyme", {}).found());
  ScCache restarted(folder.name);
  restarted.startup();
  OM_CHECK(!sys::exists(damaged.path) && !sys::exists(old.path));
  OM_CHECK(restarted.usage().tracks == 0);
}

}  // namespace
}  // namespace omapp
