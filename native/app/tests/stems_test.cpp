// The stems cache and its progress parser, in a temporary folder only.
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <string>
#include <system_error>

#include "om_test.h"
#include "stems/demucs.h"
#include "stems/stems_cache.h"

using namespace omapp;

namespace {

struct TempFolder {
  std::filesystem::path path;

  explicit TempFolder(const std::string& name) {
    const auto stamp = std::chrono::high_resolution_clock::now().time_since_epoch().count();
    path = std::filesystem::temp_directory_path() / ("openmix-" + name + "-" + std::to_string(stamp));
    std::filesystem::create_directories(path);
  }
  ~TempFolder() {
    std::error_code error;
    std::filesystem::remove_all(path, error);
  }
};

std::string utf8(const std::filesystem::path& path) {
  return path.string();  // the temporary names of these tests are ASCII
}

void append16(std::string& out, uint16_t value) {
  out.push_back(static_cast<char>(value & 255));
  out.push_back(static_cast<char>(value >> 8));
}

void append32(std::string& out, uint32_t value) {
  append16(out, static_cast<uint16_t>(value & 65535));
  append16(out, static_cast<uint16_t>(value >> 16));
}

void makeWav(const std::string& path, size_t frames, int rate = 48000) {
  std::string bytes;
  const uint32_t dataBytes = static_cast<uint32_t>(frames * 2);
  bytes.append("RIFF", 4);
  append32(bytes, 36 + dataBytes);
  bytes.append("WAVEfmt ", 8);
  append32(bytes, 16);
  append16(bytes, 1);
  append16(bytes, 1);
  append32(bytes, static_cast<uint32_t>(rate));
  append32(bytes, static_cast<uint32_t>(rate * 2));
  append16(bytes, 2);
  append16(bytes, 16);
  bytes.append("data", 4);
  append32(bytes, dataBytes);
  bytes.resize(bytes.size() + dataBytes, '\0');
  sys::makeDirs(sys::folderOf(path));
  OM_CHECK(sys::writeFile(path, bytes));
}

void makeSource(const std::string& path, const std::string& contents = "source") {
  sys::makeDirs(sys::folderOf(path));
  OM_CHECK(sys::writeFile(path, contents));
}

void mark(const std::string& folder, const sys::Entry& source, double usedMs) {
  const std::string text = "{\"size\":" + std::to_string(source.size) +
                           ",\"mtimeMs\":" + std::to_string(source.modified * 1000) +
                           ",\"duration\":1,\"used\":" + std::to_string(usedMs) + "}";
  OM_CHECK(sys::writeFile(sys::join(folder, "source.json"), text));
}

StemSet makeSet(StemsCache& cache, const std::string& source, double usedMs) {
  sys::Entry info;
  OM_CHECK(sys::info(source, info));
  const std::string folder = cache.folder(source);
  sys::makeDirs(folder);
  for (const std::string_view name : kStemNames) makeWav(sys::join(folder, std::string(name) + ".wav"), 48000);
  mark(folder, info, usedMs);
  return cache.files(folder);
}

}  // namespace

OM_TEST(stems_md5_and_progress_lines) {
  OM_CHECK(md5Hex("") == "d41d8cd98f00b204e9800998ecf8427e");
  OM_CHECK(md5Hex("a") == "0cc175b9c0f1b6a831c399e269772661");
  OM_CHECK(md5Hex("abc") == "900150983cd24fb0d6963f7d28e17f72");
  OM_CHECK(md5Hex("message digest") == "f96b697d7cb7938d525a2f31aaf161d0");
  OM_CHECK(stemsHash("abc") == "900150983cd2");
  OM_CHECK(md5Hex("12345678901234567890123456789012345678901234567890123456789012345678901234567890") ==
           "57edf4a22be3c955ac49da2e2107b67a");

  OM_CHECK_NEAR(stemsProgress("  0%|          | 0/10"), 0, 1e-9);
  OM_CHECK_NEAR(stemsProgress(" 42%|####2     | 4/10"), 0.42, 1e-9);
  OM_CHECK_NEAR(stemsProgress("10% then 75.5%"), 0.755, 1e-9);
  OM_CHECK_NEAR(stemsProgress("nothing here", 0.4), 0.4, 1e-9);
  OM_CHECK_NEAR(stemsProgress("not a percentage: 120%", 0.4), 0.4, 1e-9);
  OM_CHECK_NEAR(demucsProgress("100%|##########|"), 1, 1e-9);
  OM_CHECK_NEAR(demucsProgress("plain", 0.25), 0.25, 1e-9);
}

OM_TEST(stems_cache_valid_changed_source_and_cut_wav) {
  TempFolder temp("stems-valid");
  const std::string data = utf8(temp.path / "native");
  const std::string source = utf8(temp.path / "music" / "track.wav");
  makeSource(source);
  StemsCache cache(data);
  const StemSet made = makeSet(cache, source, 1000);

  StemSet found;
  OM_CHECK(cache.find(source, found));
  OM_CHECK(!found.readOnly);
  OM_CHECK(found.folder == made.folder);
  for (size_t i = 0; i < found.paths.size(); i++) OM_CHECK(found.paths[i] == made.paths[i]);
  OM_CHECK_NEAR(wavDuration(found.paths[0]), 1, 1e-9);

  makeSource(source, "the source now has another size");
  OM_CHECK(!cache.find(source, found));

  const std::string cut = utf8(temp.path / "cut.wav");
  OM_CHECK(sys::writeFile(cut, std::string("RIFF\x24\x00\x00\x00WAVE", 12)));
  OM_CHECK(wavDuration(cut) < 0);
  OM_CHECK(wavDuration(utf8(temp.path / "absent.wav")) < 0);
}

OM_TEST(stems_cache_sweep_and_cap) {
  TempFolder temp("stems-cap");
  StemsCache cache(utf8(temp.path / "native"));
  const std::string firstSource = utf8(temp.path / "music" / "first.wav");
  const std::string secondSource = utf8(temp.path / "music" / "second.wav");
  makeSource(firstSource, "first");
  makeSource(secondSource, "second");
  const double soon = sys::unixTime() * 1000 + 60000;  // after the date of the files, which counts too
  const StemSet first = makeSet(cache, firstSource, soon);
  const StemSet second = makeSet(cache, secondSource, soon + 1000);

  const std::string half = sys::join(cache.root(), "aaaaaaaaaaaa");
  sys::makeDirs(half);
  makeWav(sys::join(half, "vocals.wav"), 480);
  const std::string temporary = sys::join(cache.root(), "tmp-bbbbbbbbbbbb");
  sys::makeDirs(temporary);
  const StemsUsage before = cache.usage(true);
  OM_CHECK(before.tracks == 2);
  OM_CHECK(!sys::exists(half));
  OM_CHECK(!sys::exists(temporary));

  const double oneSet = static_cast<double>(before.bytes) / 2;
  const double capGb = oneSet * 1.5 / (1024.0 * 1024.0 * 1024.0);
  const StemsUsage left = cache.prune(capGb, false);
  OM_CHECK(left.tracks == 1);
  OM_CHECK(!sys::exists(first.folder));
  OM_CHECK(sys::exists(second.folder));
  OM_CHECK(left.bytes < before.bytes);

  cache.clear();
  OM_CHECK(!sys::exists(second.folder));
  OM_CHECK(cache.usage().tracks == 0);
}

OM_TEST(stems_cache_electron_entry_is_never_touched) {
  TempFolder temp("stems-legacy");
  const std::string source = utf8(temp.path / "music" / "legacy.wav");
  makeWav(source, 48000);
  const std::string options = utf8(temp.path / "electron" / "options.electronCache");
  StemsCache cache(utf8(temp.path / "native"), options);
  const std::string folder = sys::join(cache.legacyRoot(), stemsHash(source));
  sys::makeDirs(folder);
  for (const std::string_view name : kStemNames) makeWav(sys::join(folder, std::string(name) + ".wav"), 48000);

  // An old set has no source.json: reading it must not create one either.
  StemSet found;
  OM_CHECK(cache.find(source, found));
  OM_CHECK(found.readOnly);
  OM_CHECK(found.folder == folder);
  OM_CHECK(!sys::exists(sys::join(folder, "source.json")));
  const StemsUsage own = cache.usage();
  OM_CHECK(own.bytes == 0 && own.tracks == 0);

  cache.prune(0.000000001, false);
  cache.clear();
  OM_CHECK(sys::exists(folder));
  for (const std::string_view name : kStemNames) {
    OM_CHECK(sys::exists(sys::join(folder, std::string(name) + ".wav")));
  }
  OM_CHECK(!sys::exists(sys::join(folder, "source.json")));
}
