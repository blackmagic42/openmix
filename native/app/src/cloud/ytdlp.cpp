#include "cloud/ytdlp.h"

#include "om/json.h"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>

namespace omapp::ytdlp {

namespace {

std::string_view trim(std::string_view s) {
  const size_t first = s.find_first_not_of(" \t\r\n\v\f");
  if (first == std::string_view::npos) return {};
  return s.substr(first, s.find_last_not_of(" \t\r\n\v\f") - first + 1);
}

// JavaScript slice counts UTF-16 units. Keep the last UTF-8 character whole.
std::string clipped(std::string_view s, size_t limit) {
  size_t end = 0;
  while (end < s.size()) {
    const auto c = static_cast<unsigned char>(s[end]);
    const size_t width = c < 0x80 ? 1u : c < 0xe0 ? 2u : c < 0xf0 ? 3u : 4u;
    const size_t units = width == 4 ? 2u : 1u;
    if (units > limit || width > s.size() - end) break;
    limit -= units;
    end += width;
  }
  return std::string(s.substr(0, end));
}

bool stopped(const sys::CancelFlag& flag) { return flag && flag->load(); }

// ---- release checksum ------------------------------------------------------
// SHA-256 of the bytes in memory. Only the checked bytes go to the executable.
std::string sha256(std::string_view bytes) {
  constexpr uint32_t k[] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
  };
  std::array<uint32_t, 8> state{0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                                0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
  const uint64_t bits = static_cast<uint64_t>(bytes.size()) * 8u;
  const size_t padded = (bytes.size() + 72u) & ~size_t{63};
  for (size_t block = 0; block < padded; block += 64) {
    uint32_t words[64]{};
    for (size_t j = 0; j < 64; ++j) {
      const size_t at = block + j;
      uint32_t value = 0;
      if (at < bytes.size()) value = static_cast<unsigned char>(bytes[at]);
      else if (at == bytes.size()) value = 0x80u;
      else if (at >= padded - 8) value = static_cast<uint32_t>((bits >> ((padded - at - 1) * 8)) & 255u);
      words[j / 4] = (words[j / 4] << 8) | value;
    }
    for (size_t j = 16; j < 64; ++j) {
      const uint32_t x = words[j - 15], y = words[j - 2];
      const uint32_t s0 = std::rotr(x, 7) ^ std::rotr(x, 18) ^ (x >> 3);
      const uint32_t s1 = std::rotr(y, 17) ^ std::rotr(y, 19) ^ (y >> 10);
      words[j] = words[j - 16] + s0 + words[j - 7] + s1;
    }
    auto [a, b, c, d, e, f, g, h] = state;
    for (size_t j = 0; j < 64; ++j) {
      const uint32_t sum1 = std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25);
      const uint32_t t1 = h + sum1 + ((e & f) ^ (~e & g)) + k[j] + words[j];
      const uint32_t sum0 = std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22);
      const uint32_t t2 = sum0 + ((a & b) ^ (a & c) ^ (b & c));
      h = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    const uint32_t round[] = {a, b, c, d, e, f, g, h};
    for (size_t j = 0; j < state.size(); ++j) state[j] += round[j];
  }
  std::string out;
  for (uint32_t word : state) {
    for (int shift = 28; shift >= 0; shift -= 4) out += "0123456789abcdef"[(word >> shift) & 15u];
  }
  return out;
}

std::string checksum(std::string_view manifest) {
  while (!manifest.empty()) {
    const size_t end = manifest.find('\n');
    const auto row = trim(manifest.substr(0, end));
    if (row.size() > 65 && (row[64] == ' ' || row[64] == '\t')) {
      auto asset = trim(row.substr(64));
      if (asset.starts_with('*')) asset.remove_prefix(1);
      if (asset == "yt-dlp.exe") return sys::lower(row.substr(0, 64));
    }
    if (end == std::string_view::npos) break;
    manifest.remove_prefix(end + 1);
  }
  return {};
}

// ---- helper lifetime -------------------------------------------------------
struct Exit {
  int code = -1;
  bool killed = false;
};

Exit run(sys::ProcessOptions& options, int seconds, const sys::CancelFlag& cancel) {
  using Clock = std::chrono::steady_clock;
  if (stopped(cancel)) return {-1, true};
  std::mutex mutex;
  std::condition_variable wake;
  bool finished = false;
  Exit result;
  options.env.emplace_back("PYTHONIOENCODING", "utf-8");
  options.exit = [&](int status) {
    std::lock_guard lock(mutex);
    result.code = status;
    finished = true;
    wake.notify_one();
  };
  auto process = sys::start(options, nullptr);
  if (!process) return {-1, true};
  process->closeInput();
  const auto deadline = Clock::now() + std::chrono::seconds(seconds);
  {
    std::unique_lock lock(mutex);
    while (!finished) {
      if (stopped(cancel) || (seconds > 0 && Clock::now() >= deadline)) {
        result.killed = true;
        process->kill();
        break;
      }
      wake.wait_for(lock, std::chrono::milliseconds(50));
    }
  }
  // The process joins both readers. Never destroy it from a pipe callback.
  process.reset();
  return result;
}

Program probe(const std::string& path, const std::string& source, const sys::CancelFlag& cancel) {
  if (path.empty() || !sys::exists(path) || stopped(cancel)) return {};
  sys::ProcessOptions options;
  options.exe = path;
  options.args = {"--ignore-config", "--version"};
  std::string version;
  options.line = [&](const std::string& line) {
    if (!trim(line).empty()) version = trim(line);
  };
  options.errorLine = [](const std::string&) {};
  const Exit result = run(options, 30, cancel);
  if (result.killed || result.code != 0 || version.empty()) return {};
  // The native executable has no bundled Node. yt-dlp also recognizes Deno itself.
  return {path, version, source, sys::findProgram("node.exe")};
}

std::string managed(const std::string& dataDir) { return sys::join(sys::join(dataDir, "bin"), "yt-dlp.exe"); }

std::string lastError(std::string_view text) {
  auto last = trim(text);
  const size_t split = last.find_last_of("\r\n");
  if (split != std::string_view::npos) last = trim(last.substr(split + 1));
  if (last.starts_with("ERROR:")) last = trim(last.substr(6));
  return std::string(last);
}

}  // namespace

// ---- discovery and installation --------------------------------------------
Program find(const std::string& dataDir, const std::string& custom, const sys::CancelFlag& cancel) {
  if (!dataDir.empty()) {
    auto local = probe(managed(dataDir), "openmix", cancel);
    if (local.ok()) return local;
  }
  auto selected = probe(custom, "custom", cancel);
  if (selected.ok() || stopped(cancel)) return selected;
  return probe(sys::findProgram("yt-dlp.exe"), "system", cancel);
}

Installation install(const std::string& dataDir, const sys::CancelFlag& cancel,
                     const std::function<void(uint64_t, uint64_t)>& progress) {
  const std::string base = "https://github.com/yt-dlp/yt-dlp/releases/latest/download/";
  if (dataDir.empty() || !sys::makeDirs(sys::join(dataDir, "bin"))) return {{}, "disk"};
  sys::WebRequest request;
  request.cancel = cancel;
  request.url = base + "SHA2-256SUMS";
  request.limit = size_t{1} << 20;
  const auto sums = sys::fetch(request);
  if (!sums.ok()) return {{}, sums.error.empty() ? "http " + std::to_string(sums.status) : sums.error};
  const std::string expected = checksum(sums.body);
  if (expected.empty()) return {{}, "checksum"};
  request.url = base + "yt-dlp.exe";
  request.limit = size_t{128} << 20;
  request.progress = progress;
  const auto binary = sys::fetch(request);
  if (!binary.ok()) return {{}, binary.error.empty() ? "http " + std::to_string(binary.status) : binary.error};
  if (binary.body.size() < 1000000u || sha256(binary.body) != expected) return {{}, "checksum"};
  if (stopped(cancel)) return {{}, "cancelled"};
  const std::string path = managed(dataDir);
  if (!sys::writeFile(path, binary.body)) return {{}, "disk"};
  auto program = probe(path, "openmix", cancel);
  if (!program.ok()) return {{}, stopped(cancel) ? "cancelled" : "start"};
  return {std::move(program), {}};
}

// ---- arguments -------------------------------------------------------------
Arguments downloadArgs(const std::string& url, const std::string& folder, const std::string& runtime, const Arguments& cookies) {
  Arguments args{"--ignore-config"};
  if (!runtime.empty()) args.insert(args.end(), {"--js-runtimes", "node:" + runtime});
  args.insert(args.end(), cookies.begin(), cookies.end());
  // Percent signs in a folder name are literal in the output template.
  std::string escaped;
  for (char c : folder) {
    if (c == '%') escaped += '%';
    escaped += c;
  }
  args.insert(args.end(), {"--no-playlist", "--newline", "--progress", "--no-colors", "--encoding", "utf-8",
                           "-f", "bestaudio[ext=m4a]/bestaudio/best", "--windows-filenames", "--trim-filenames", "200",
                           "-o", sys::join(escaped, "%(title)s.%(ext)s"),
                           "--print", "after_move:OMFILE\t%(filepath)s\t%(uploader)s\t%(title)s", "--", url});
  return args;
}

Arguments searchArgs(std::string_view query, int count, const Arguments& cookies) {
  Arguments args{"--ignore-config"};
  args.insert(args.end(), cookies.begin(), cookies.end());
  args.insert(args.end(), {"--flat-playlist", "-J", "--no-warnings", "--encoding", "utf-8", "--",
                           "ytsearch" + std::to_string(std::clamp(count, 1, 40)) + ":" + clipped(trim(query), 200)});
  return args;
}

std::string cleanName(std::string_view text) {
  std::string result;
  bool space = false;
  for (char c : text) {
    if (static_cast<unsigned char>(c) < 32 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos) c = '_';
    if (c == ' ') {
      space = !result.empty();
    } else {
      if (space) result += ' ';
      space = false;
      result += c;
    }
  }
  return clipped(result, 150);
}

bool needsSignIn(std::string_view error) {
  const std::string message = sys::lower(error);
  for (const char* part : {"sign in", "not a bot", "confirm you", "login required", "--cookies"}) {
    if (message.find(part) != std::string::npos) return true;
  }
  return false;
}

// ---- download --------------------------------------------------------------
bool Output::line(std::string_view text) {
  auto s = trim(text);
  if (s.starts_with("OMFILE\t")) {
    s.remove_prefix(7);
    const size_t first = s.find('\t');
    if (first == std::string_view::npos) return false;
    const size_t second = s.find('\t', first + 1);
    if (second == std::string_view::npos) return false;
    files.push_back({std::string(s.substr(0, first)), std::string(s.substr(first + 1, second - first - 1)), std::string(s.substr(second + 1))});
    return false;
  }
  if (s.starts_with("ERROR:")) error = lastError(s);
  if (!s.starts_with("[download]")) return false;
  s = trim(s.substr(10));
  if (s.starts_with("Downloading item ")) {
    s.remove_prefix(17);
    const size_t split = s.find(" of ");
    if (split == std::string_view::npos) return false;
    int current = 0, total = 0;
    const auto left = std::from_chars(s.data(), s.data() + split, current);
    const auto right = std::from_chars(s.data() + split + 4, s.data() + s.size(), total);
    if (left.ec != std::errc{} || left.ptr != s.data() + split || right.ec != std::errc{}) return false;
    progress.item = current;
    progress.of = total;
    progress.percent = 0;
    return true;
  }
  if (s.starts_with("Destination: ")) {
    progress.title = sys::withoutExtension(sys::fileName(std::string(s.substr(13))));
    progress.percent = 0;
    return true;
  }
  const size_t already = s.find(" has already been downloaded");
  if (already != std::string_view::npos) {
    const std::string path(trim(s.substr(0, already)));
    files.push_back({path, {}, sys::withoutExtension(sys::fileName(path))});
    return false;
  }
  const size_t pct = s.find('%');
  if (pct == std::string_view::npos || pct == 0) return false;
  double value = 0;
  const auto parsed = std::from_chars(s.data(), s.data() + pct, value, std::chars_format::fixed);
  if (parsed.ec != std::errc{} || parsed.ptr != s.data() + pct || !std::isfinite(value) || value < 0) return false;
  progress.percent = value;
  return true;
}

Download download(const Program& program, const std::string& url, const std::string& folder, const Arguments& cookies,
                  const sys::CancelFlag& cancel, const std::function<void(const Progress&)>& progress) {
  Download result;
  const auto prefix = sys::lower(std::string_view(url).substr(0, 8));
  if (!program.ok() || (!prefix.starts_with("http://") && prefix != "https://") || url.find('\0') != std::string::npos) {
    result.error = program.ok() ? "bad-url" : "missing";
    return result;
  }
  if (folder.empty() || !sys::makeDirs(folder)) {
    result.error = "disk";
    return result;
  }
  Output output;
  std::mutex lines;
  sys::ProcessOptions options;
  options.exe = program.exe;
  options.args = downloadArgs(url, folder, program.runtime, cookies);
  options.line = [&](const std::string& text) {
    std::lock_guard lock(lines);
    if (output.line(text) && progress && !stopped(cancel)) progress(output.progress);
  };
  const Exit status = run(options, 0, cancel);
  result.code = status.code;
  result.killed = status.killed || stopped(cancel);
  if (result.killed) {
    result.error = stopped(cancel) ? "cancelled" : "start";
    return result;
  }
  for (const auto& file : output.files) {
    std::string path = file.path;
    // Metadata printed by a remote page cannot name files in another folder.
    if (!sys::samePath(sys::folderOf(path), folder) || path.find('\0') != std::string::npos) continue;
    const std::string name = sys::fileName(path);
    if (name.empty() || name == "." || name == ".." || name.find(':') != std::string::npos) continue;
    sys::Entry entry;
    if (!sys::info(path, entry) || entry.dir) continue;
    const std::string base = sys::withoutExtension(name);
    if (!file.uploader.empty() && base.find(" - ") == std::string::npos && file.title.find(" - ") == std::string::npos) {
      const std::string target = sys::join(folder, cleanName(file.uploader) + " - " + cleanName(base) + name.substr(base.size()));
      if (sys::moveFile(path, target)) {
        path = target;
        if (!sys::info(path, entry)) continue;
      }
    }
    if (std::none_of(result.files.begin(), result.files.end(), [&](const sys::Entry& previous) { return sys::samePath(previous.path, path); })) {
      result.files.push_back(std::move(entry));
    }
  }
  if (result.files.empty() || status.code != 0) result.error = output.error;
  if (result.files.empty() && result.error.empty()) result.error = status.code == 0 ? "empty" : "exit " + std::to_string(status.code);
  return result;
}

// ---- search ----------------------------------------------------------------
Search parseSearch(std::string_view text, std::string_view errors) {
  Search result;
  om::json::Value root;
  std::string detail;
  if (!om::json::parse(text, root, &detail) || !root.isObject()) {
    result.error = lastError(errors);
    if (result.error.empty()) result.error = "search";
    return result;
  }
  for (const auto& row : root["entries"].items()) {
    Item item;
    item.id = row["id"].asString();
    if (item.id.empty()) continue;
    item.url = row["url"].asString();
    if (!item.url.starts_with("https://") && !item.url.starts_with("http://")) item.url = "https://www.youtube.com/watch?v=" + item.id;
    item.title = row["title"].asString();
    if (item.title.empty()) item.title = item.id;
    item.author = row["channel"].asString();
    if (item.author.empty()) item.author = row["uploader"].asString();
    if (item.author.ends_with(" - Topic")) item.author.resize(item.author.size() - 8);
    item.seconds = row["duration"].asNumber(0);
    result.items.push_back(std::move(item));
  }
  return result;
}

Search search(const Program& program, const std::string& query, int count, const Arguments& cookies, const sys::CancelFlag& cancel) {
  if (trim(query).empty()) return {};
  if (!program.ok()) return {{}, "missing", false};
  std::string output, errors;
  sys::ProcessOptions options;
  options.exe = program.exe;
  options.args = searchArgs(query, count, cookies);
  options.line = [&](const std::string& line) { output += line + '\n'; };
  options.errorLine = [&](const std::string& line) {
    errors += line + '\n';
    if (errors.size() > 2000) errors.erase(0, errors.size() - 2000);
  };
  const Exit status = run(options, 40, cancel);
  if (stopped(cancel)) return {{}, "cancelled", true};
  if (status.killed) return {{}, status.code == -1 ? "start" : "timeout", true};
  return parseSearch(output, errors);
}

}  // namespace omapp::ytdlp
