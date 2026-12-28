// Downloads without a network, a helper process or a window.
#include "om_test.h"

#include "cloud/downloads.h"
#include "cloud/yt_account.h"
#include "cloud/ytdlp.h"
#include "sys/http.h"

#include <algorithm>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace omapp {

extern std::function<bool(std::string_view, std::string&)> ytSeal, ytUnseal;

namespace {

bool hasArgument(const ytdlp::Arguments& args, std::string_view value) {
  return std::find(args.begin(), args.end(), value) != args.end();
}

std::string cookieLine(const std::string& name, const std::string& value, int expiry = 0) {
  return ".youtube.com\tTRUE\t/\tTRUE\t" + std::to_string(expiry) + '\t' + name + '\t' + value + '\n';
}

}  // namespace

// ---- arguments -------------------------------------------------------------
OM_TEST(download_arguments) {
  const std::string url = "https://www.youtube.com/watch?v=abc&list=xyz";
  const std::string folder = "C:\\Music\\100% live";
  const auto args = ytdlp::downloadArgs(url, folder, "C:\\Program Files\\node.exe");
  OM_CHECK(args.size() >= 2);
  OM_CHECK(args[args.size() - 2] == "--");
  OM_CHECK(args.back() == url);
  OM_CHECK(hasArgument(args, "--ignore-config"));
  OM_CHECK(hasArgument(args, "--no-playlist"));
  OM_CHECK(hasArgument(args, "--newline"));
  OM_CHECK(hasArgument(args, "--progress"));
  OM_CHECK(hasArgument(args, "--no-colors"));
  OM_CHECK(hasArgument(args, "utf-8"));
  OM_CHECK(hasArgument(args, "bestaudio[ext=m4a]/bestaudio/best"));
  OM_CHECK(hasArgument(args, "--windows-filenames"));
  OM_CHECK(hasArgument(args, "--trim-filenames"));
  OM_CHECK(hasArgument(args, "200"));
  OM_CHECK(hasArgument(args, "node:C:\\Program Files\\node.exe"));
  OM_CHECK(hasArgument(args, sys::join("C:\\Music\\100%% live", "%(title)s.%(ext)s")));
  OM_CHECK(hasArgument(args, "after_move:OMFILE\t%(filepath)s\t%(uploader)s\t%(title)s"));
  OM_CHECK(!hasArgument(args, "--cookies"));
  OM_CHECK(!hasArgument(args, "--cookies-from-browser"));
  OM_CHECK(!hasArgument(args, "--audio-format"));

  const auto retry = ytdlp::downloadArgs(url, folder, {}, {"--cookies", "temporary file.txt"});
  OM_CHECK(hasArgument(retry, "--cookies"));
  OM_CHECK(hasArgument(retry, "temporary file.txt"));
  OM_CHECK(!hasArgument(retry, "--js-runtimes"));
  OM_CHECK(retry.back() == url);
  const auto browser = ytdlp::downloadArgs(url, folder, {}, {"--cookies-from-browser", "firefox"});
  OM_CHECK(hasArgument(browser, "--cookies-from-browser"));
  OM_CHECK(hasArgument(browser, "firefox"));
}

OM_TEST(download_search_arguments) {
  const auto args = ytdlp::searchArgs("  Artist - Title  ");
  OM_CHECK(args.size() >= 2);
  OM_CHECK(args[args.size() - 2] == "--");
  OM_CHECK(args.back() == "ytsearch20:Artist - Title");
  OM_CHECK(hasArgument(args, "--flat-playlist"));
  OM_CHECK(hasArgument(args, "-J"));
  OM_CHECK(hasArgument(args, "--no-warnings"));
  OM_CHECK(!hasArgument(args, "--cookies-from-browser"));
  OM_CHECK(ytdlp::searchArgs("mix", -2).back() == "ytsearch1:mix");
  OM_CHECK(ytdlp::searchArgs("mix", 100).back() == "ytsearch40:mix");
  OM_CHECK(ytdlp::searchArgs(std::string(201, 'x')).back() == "ytsearch20:" + std::string(200, 'x'));
  OM_CHECK(ytdlp::searchArgs("--version", 3).back() == "ytsearch3:--version");
  const auto retry = ytdlp::searchArgs("mix", 20, {"--cookies", "temporary.txt"});
  OM_CHECK(hasArgument(retry, "temporary.txt"));
  OM_CHECK(retry.back() == "ytsearch20:mix");
}

// ---- helper output ---------------------------------------------------------
OM_TEST(download_progress_lines) {
  ytdlp::Output output;
  OM_CHECK(output.progress.item == 1 && output.progress.of == 1);
  OM_CHECK(output.line("[download] Downloading item 2 of 12"));
  OM_CHECK(output.progress.item == 2 && output.progress.of == 12);
  OM_CHECK(output.line("[download] Destination: C:\\Music\\Artist - Live.2025.m4a"));
  OM_CHECK(output.progress.title == "Artist - Live.2025");
  OM_CHECK(output.line("  [download]   43.7% of 8.00MiB at 1.5MiB/s ETA 00:03\r"));
  OM_CHECK_NEAR(output.progress.percent, 43.7, 1e-9);
  OM_CHECK(!output.line("[download] Unknown speed"));
  OM_CHECK(!output.line("[download] NaN%"));
  OM_CHECK(!output.line("[download] 2x%"));
  OM_CHECK_NEAR(output.progress.percent, 43.7, 1e-9);
  OM_CHECK(output.line("[download] 100% of 8.00MiB"));
  OM_CHECK_NEAR(output.progress.percent, 100, 1e-9);
  OM_CHECK(!output.line("OMFILE\tC:\\Music\\Live.m4a\tArtist\tLive"));
  OM_CHECK(output.files.size() == 1);
  OM_CHECK(output.files[0].path == "C:\\Music\\Live.m4a");
  OM_CHECK(output.files[0].uploader == "Artist");
  OM_CHECK(output.files[0].title == "Live");
  OM_CHECK(!output.line("OMFILE\tbroken"));
  OM_CHECK(output.files.size() == 1);
  OM_CHECK(!output.line("[download] C:\\Music\\Old.webm has already been downloaded"));
  OM_CHECK(output.files.size() == 2);
  OM_CHECK(output.files[1].title == "Old");
  OM_CHECK(output.files[1].uploader.empty());
  OM_CHECK(!output.line("ERROR:   Sign in to confirm your age"));
  OM_CHECK(output.error == "Sign in to confirm your age");
  OM_CHECK(ytdlp::needsSignIn(output.error));
  OM_CHECK(ytdlp::needsSignIn("Please confirm you are not a bot"));
  OM_CHECK(ytdlp::needsSignIn("LOGIN REQUIRED"));
  OM_CHECK(!ytdlp::needsSignIn("Video unavailable"));
}

OM_TEST(download_search_output) {
  const auto result = ytdlp::parseSearch(R"({"entries":[null,{},
    {"id":"a1","title":"Track","channel":"Artist - Topic","uploader":"Other","duration":123.5},
    {"id":"b2","url":"https://youtu.be/b2","uploader":"Second"},
    {"id":"c3","url":"file:///invalid","channel":"Topic - Topic Extra","duration":null}]})", {});
  OM_CHECK(result.error.empty());
  OM_CHECK(result.items.size() == 3);
  OM_CHECK(result.items[0].url == "https://www.youtube.com/watch?v=a1");
  OM_CHECK(result.items[0].title == "Track");
  OM_CHECK(result.items[0].author == "Artist");
  OM_CHECK_NEAR(result.items[0].seconds, 123.5, 1e-9);
  OM_CHECK(result.items[1].url == "https://youtu.be/b2");
  OM_CHECK(result.items[1].title == "b2");
  OM_CHECK(result.items[1].author == "Second");
  OM_CHECK(result.items[2].url == "https://www.youtube.com/watch?v=c3");
  OM_CHECK(result.items[2].author == "Topic - Topic Extra");
  OM_CHECK(result.items[2].seconds == 0);
  OM_CHECK(ytdlp::parseSearch("{\"entries\":[]}", {}).items.empty());
  const auto broken = ytdlp::parseSearch("{", "warning\r\nERROR: Login required\r\n");
  OM_CHECK(broken.error == "Login required");
  OM_CHECK(broken.items.empty());
  OM_CHECK(!ytdlp::parseSearch("", {}).error.empty());
}

OM_TEST(download_clean_names) {
  OM_CHECK(ytdlp::cleanName("  Artist    -   Title  ") == "Artist - Title");
  OM_CHECK(ytdlp::cleanName("a<b>c:d\"e/f\\g|h?i*j") == "a_b_c_d_e_f_g_h_i_j");
  OM_CHECK(ytdlp::cleanName("a\tb\nc") == "a_b_c");
  OM_CHECK(ytdlp::cleanName("Été à Paris") == "Été à Paris");
  OM_CHECK(ytdlp::cleanName(std::string(151, 'x')) == std::string(150, 'x'));
  OM_CHECK(ytdlp::cleanName(std::string(149, 'x') + "🎧") == std::string(149, 'x'));
  OM_CHECK(ytdlp::cleanName(std::string(148, 'x') + "🎧!") == std::string(148, 'x') + "🎧");
}

// ---- links -----------------------------------------------------------------
OM_TEST(download_links) {
  OM_CHECK(Downloads::isLink("  https://youtu.be/abc  "));
  OM_CHECK(Downloads::isLink("HTTP://example.org/page?x=1&y=2"));
  OM_CHECK(Downloads::isLink("https://soundcloud.com/artist/title"));
  OM_CHECK(!Downloads::isLink(""));
  OM_CHECK(!Downloads::isLink("https://"));
  OM_CHECK(!Downloads::isLink("https:///path"));
  OM_CHECK(!Downloads::isLink("https://a.org/a b"));
  OM_CHECK(!Downloads::isLink("https://a.org/\nhttps://b.org/"));
  OM_CHECK(!Downloads::isLink("file:///music/test.wav"));
  OM_CHECK(!Downloads::isLink("javascript:alert(1)"));
  OM_CHECK(!Downloads::isLink("--version"));
  OM_CHECK(isYouTubeUrl("https://music.youtube.com/watch?v=abc"));
  OM_CHECK(isYouTubeUrl("HTTP://YOUTU.BE./abc"));
  OM_CHECK(isYouTubeUrl("https://www.youtube.com:443/"));
  OM_CHECK(!isYouTubeUrl("https://notyoutube.com/"));
  OM_CHECK(!isYouTubeUrl("https://youtube.com.example.org/"));
  OM_CHECK(!isYouTubeUrl("https://youtube.com@example.org/"));
  OM_CHECK(!isYouTubeUrl("https://example.org/?next=youtube.com"));
  OM_CHECK(!isYouTubeUrl("https://youtube.com:99999/"));
  OM_CHECK(!isYouTubeUrl("ftp://youtube.com/"));
}

OM_TEST(download_url_encoding) {
  OM_CHECK(sys::urlEncode("").empty());
  OM_CHECK(sys::urlEncode("a b&c") == "a%20b%26c");
  OM_CHECK(sys::urlEncode("azAZ09-._~") == "azAZ09-._~");
  OM_CHECK(sys::urlEncode("/?#=+%") == "%2F%3F%23%3D%2B%25");
  OM_CHECK(sys::urlEncode("été") == "%C3%A9t%C3%A9");
  OM_CHECK(sys::urlEncode(std::string_view("a\0b", 3)) == "a%00b");
  sys::WebAnswer answer;
  answer.headers.emplace_back("content-type", "application/json");
  OM_CHECK(answer.header("Content-Type") == "application/json");
  OM_CHECK(answer.header("missing").empty());
}

// ---- YouTube session, synthetic data only ----------------------------------
OM_TEST(download_jar_parse_and_write) {
  const std::string valid = "#HttpOnly_" + cookieLine("LOGIN_INFO", "sample", 2000);
  const std::string input = "# Netscape HTTP Cookie File\r\n\r\n" + valid + cookieLine("SESSION", "test") +
      cookieLine("EMPTY", "") + cookieLine("OLD", "expired", 999) + cookieLine("BOUNDARY", "expired", 1000) +
      ".google.com\tTRUE\t/\tTRUE\t0\tLOGIN_INFO\twrong\n"
      ".notyoutube.com\tTRUE\t/\tTRUE\t0\tLOGIN_INFO\twrong\n"
      ".youtube.com\tTRUE\t/\tTRUE\tbad\tINVALID\tvalue\n"
      "invalid\tline\n";
  const auto jar = YtJar::parse(input, 1000);
  OM_CHECK(jar.signedIn);
  OM_CHECK(jar.lines.size() == 2);
  OM_CHECK(jar.lines[0].starts_with("#HttpOnly_"));
  const std::string saved = jar.text();
  OM_CHECK(saved.starts_with("# Netscape HTTP Cookie File\n"));
  OM_CHECK(saved.ends_with('\n'));
  OM_CHECK(saved.find("wrong") == std::string::npos);
  const auto roundTrip = YtJar::parse(saved, 1000);
  OM_CHECK(roundTrip.lines == jar.lines);
  OM_CHECK(roundTrip.signedIn);
  const auto later = YtJar::parse(saved, 2000);
  OM_CHECK(!later.signedIn);
  OM_CHECK(later.lines.size() == 1);
  OM_CHECK(!YtJar::parse(cookieLine("LOGIN_INFO", ""), 0).signedIn);
}

OM_TEST(download_jar_web_cookies) {
  const std::vector<sys::WebCookie> cookies = {
      {"LOGIN_INFO", "sample", ".youtube.com", "/", 2000.9, true, true},
      {"SESSION", "test", "www.youtube.com", "", -1, false, false},
      {"OLD", "expired", ".youtube.com", "/", 900, true, false},
      {"OTHER", "ignored", ".google.com", "/", -1, true, true},
      {"BAD", "injected\nline", ".youtube.com", "/", -1, true, false}};
  const auto jar = YtJar::fromCookies(cookies, 1000);
  OM_CHECK(jar.signedIn);
  OM_CHECK(jar.lines.size() == 2);
  OM_CHECK(jar.lines[0] == "#HttpOnly_.youtube.com\tTRUE\t/\tTRUE\t2000\tLOGIN_INFO\tsample");
  OM_CHECK(jar.lines[1] == "www.youtube.com\tFALSE\t/\tFALSE\t0\tSESSION\ttest");
}

OM_TEST(download_jar_merge) {
  const auto before = YtJar::parse(cookieLine("LOGIN_INFO", "initial") + cookieLine("A", "old") + cookieLine("B", "old"), 1000);
  auto current = before;
  const auto first = YtJar::parse(cookieLine("LOGIN_INFO", "renewed") + cookieLine("A", "old") + cookieLine("B", "old"), 1000);
  current.merge(before, first, 1000);
  const auto second = YtJar::parse(cookieLine("LOGIN_INFO", "initial") + cookieLine("A", "new") + cookieLine("C", "added"), 1000);
  current.merge(before, second, 1000);
  OM_CHECK(current.signedIn);
  OM_CHECK(current.lines.size() == 3);
  OM_CHECK(current.text().find(cookieLine("LOGIN_INFO", "renewed")) != std::string::npos);
  OM_CHECK(current.text().find(cookieLine("A", "new")) != std::string::npos);
  OM_CHECK(current.text().find(cookieLine("C", "added")) != std::string::npos);
  OM_CHECK(current.text().find(cookieLine("B", "old")) == std::string::npos);
  const auto snapshot = current;
  const auto signedOut = YtJar::parse(cookieLine("A", "new"), 1000);
  current.merge(snapshot, signedOut, 1000);
  OM_CHECK(!current.signedIn);
  OM_CHECK(current.lines.size() == 1);
}

OM_TEST(download_seal_round_trip) {
  if (!ytSeal || !ytUnseal) OM_SKIP("The Windows protection provider is not linked");
  const std::string input = std::string("OpenMix\0", 8) + "été";
  std::string sealed, restored;
  OM_CHECK(ytSeal(input, sealed));
  OM_CHECK(!sealed.empty());
  OM_CHECK(sealed != input);
  OM_CHECK(ytUnseal(sealed, restored));
  OM_CHECK(restored == input);
  const size_t middle = sealed.size() / 2;
  sealed[middle] = sealed[middle] == 'A' ? 'B' : 'A';
  restored.clear();
  OM_CHECK(!ytUnseal(sealed, restored));
  OM_CHECK(!ytUnseal("invalid!", restored));
}

}  // namespace omapp
