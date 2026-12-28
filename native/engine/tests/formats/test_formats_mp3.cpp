// MP3 reader. What is in the frames, against the formulas of the standard
// (mp3_writer.h); then which samples of a file count, where the right answer is
// the one of Chromium: the files of these tests were given to it and to FFmpeg.
//
// OM_MP3_FILES=<folder> leaves them there, to do it again.
#include <cstdio>
#include <string>

#include "mp3_writer.h"

using namespace mp3test;
using om::DecodeError;

namespace {

void keep(const Bytes& file, const std::string& name) {
  static int serial = 0;
  const std::string folder = omtest::envString("OM_MP3_FILES");
  if (folder.empty()) return;
  char number[8];
  std::snprintf(number, sizeof(number), "%03d-", ++serial);
  std::ofstream f(std::filesystem::path(folder) / (number + name + ".mp3"), std::ios::binary | std::ios::trunc);
  f.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
}

// The first samples of what was decoded are these.
void checkStart(const Decoded& d, const Sound& want, const std::string& name) {
  OM_CHECK(d.ok && d.frames() >= want.frames());
  double peak = 0.01, worst = 0;
  int64_t where = 0;
  for (int64_t i = 0; i < want.frames(); i++) {
    const auto n = static_cast<size_t>(i);
    peak = std::max({peak, std::fabs(want.l[n]), std::fabs(want.r[n])});
    const double off = std::max(std::fabs(d.samples[2 * n] - want.l[n]), std::fabs(d.samples[2 * n + 1] - want.r[n]));
    if (off > worst) {
      worst = off;
      where = i;
    }
  }
  if (worst > 2e-6 * peak)
    omtest::fail("the sound expected", __FILE__, __LINE__, name + ": " + std::to_string(20 * std::log10(worst / peak)) + " dB off at sample " +
                                                               std::to_string(where) + " of " + std::to_string(want.frames()));
}

void check(const Bytes& file, const Sound& want, const std::string& name) {
  keep(file, name);
  const Decoded d = decode(file, want.l.size());
  if (!d.ok || d.total != want.frames())
    omtest::fail("the length expected", __FILE__, __LINE__, name + ": " + std::to_string(d.total) + " instead of " + std::to_string(want.frames()) + " " + d.message);
  checkStart(d, want, name);
}

// Frames of a stream without a reservoir, in any order.
Sound playFrames(const Stream& s, const std::vector<size_t>& which) {
  Player p(s.spec.channels());
  for (size_t i : which) p.play(s.spec.rate, s.frames[i]);
  return p.sound();
}
std::vector<size_t> without(const Stream& s, std::initializer_list<size_t> gone) {
  std::vector<size_t> which;
  for (size_t i = 0; i < s.frames.size(); i++)
    if (std::find(gone.begin(), gone.end(), i) == gone.end()) which.push_back(i);
  return which;
}

// The tag an encoder writes in the place of the first frame.
struct Tag {
  const char* name = "Info";
  uint32_t frames = 0, bytes = 0;  // 0 = not said
  const char* encoder = "LAME3.100";
  uint32_t delay = 576, padding = 1000;
};

Bytes tagFrame(const Stream& s, const Tag& t) {
  int bitrate = 1;
  while (s.spec.bytes(bitrate) < 200) bitrate++;
  Bytes b(s.bytes[0].begin(), s.bytes[0].begin() + 4);
  b[1] |= 1;
  b[2] = static_cast<uint8_t>(bitrate << 4 | (b[2] & 0x0C));
  b.resize(static_cast<size_t>(4 + s.spec.side()));
  text(b, t.name);
  big(b, (t.frames ? 1u : 0u) | (t.bytes ? 2u : 0u) | 4u | 8u, 4);
  if (t.frames) big(b, t.frames, 4);
  if (t.bytes) big(b, t.bytes, 4);
  b.insert(b.end(), 104, 0x40);  // positions, quality
  const size_t at = b.size();
  text(b, t.encoder);
  b.resize(at + 21);
  big(b, t.delay << 12 | t.padding, 3);
  b.resize(static_cast<size_t>(s.spec.bytes(bitrate)));
  return b;
}

Bytes join(std::initializer_list<Bytes> parts) {
  Bytes all;
  for (const Bytes& b : parts) append(all, b);
  return all;
}

Stream plain(int frames, uint64_t seed, int rate = 0, int mode = 0) {
  Spec spec;
  spec.rate = rate;
  spec.mode = mode;
  spec.frames = frames;
  spec.reservoir = false;
  spec.usual = true;
  spec.seed = seed;
  return write(spec);
}

constexpr int64_t kOwnDelay = 529;  // of any decoder, in samples

}  // namespace

OM_TEST(mp3_frames_of_every_kind) {
  uint64_t seed = 1;
  for (int round = 0; round < 2; round++) {
    for (int rate = 0; rate < 9; rate++) {
      for (int mode = 0; mode < 4; mode++) {
        for (int extension = 0; extension < (mode == 1 ? 4 : 1); extension++) {
          Spec spec;
          spec.rate = rate;
          spec.mode = mode;
          spec.extension = round ? -1 : extension;
          spec.usual = !round;
          spec.frames = rate < 3 ? 12 : 30;
          spec.seed = seed++;
          const Stream s = write(spec);
          check(s.file(), play(s), "frames-" + std::to_string(kRates[rate]) + "-" + std::to_string(mode) + std::to_string(extension));
        }
      }
    }
  }
  // nothing of the format was forgotten
  const auto seen = [](int count, int least, const char* what, int a = 0, int b = 0) {
    if (count < least)
      omtest::fail("seen often enough", __FILE__, __LINE__,
                   std::string(what) + " " + std::to_string(a) + " " + std::to_string(b) + ": " + std::to_string(count) + " times");
  };
  for (int t = 0; t < 32; t++)
    for (int i = 0; i < kPairCodes[t].count; i++) seen(gSeen.word[t][kPairCodes[t].words[i] & 0xFF], 1, "word", t, i);
  for (int t = 0; t < 2; t++)
    for (int i = 0; i < 16; i++) seen(gSeen.quad[t][i], 10, "word of four", t, i);
  for (int block = 0; block < 4; block++)
    for (int mixed = 0; mixed < (block ? 2 : 1); mixed++) seen(gSeen.block[block][mixed], 50, "block", block, mixed);
  for (int i = 0; i < 16; i++) seen(gSeen.compress1[i], 10, "scalefac_compress", i);
  for (int cut = 0; cut < 6; cut++)
    for (int kind = 0; kind < 3; kind++) seen(gSeen.cut2[cut][kind], 5, "cut of the scale factors", cut, kind);
  for (int i = 0; i < 8; i++) seen(gSeen.position1[i], 10, "position", i);
  for (int scale = 0; scale < 2; scale++)
    for (int i = 0; i < 31; i++) seen(gSeen.position2[scale][i], 1, "position of MPEG-2", scale, i);
  for (int kind = 0; kind < 2; kind++)
    for (int i = 1; i < 15; i++) seen(gSeen.bitrate[kind][i], 2, "bitrate", kind, i);
  seen(gSeen.noPosition2, 10, "no position");
  seen(gSeen.middle, 50, "M/S");
  seen(gSeen.shared, 50, "shared scale factors");
  seen(gSeen.preflag, 50, "preflag");
  seen(gSeen.coarse, 50, "coarse scale factors");
  seen(gSeen.windowGain, 50, "gain of a window");
  seen(gSeen.back, 50, "reservoir");
  seen(gSeen.farBack, 10, "whole reservoir");
  seen(gSeen.stuffing, 50, "stuffing");
  seen(gSeen.crc, 50, "checksum");
  seen(gSeen.padding, 50, "padding");
}

OM_TEST(mp3_silence_added_by_the_encoder_is_left_out) {
  static constexpr uint32_t kSilences[][2] = {{576, 1000}, {576, 529}, {576, 528}, {576, 0}, {1105, 2000}, {0, 4095}, {4095, 4095}};
  for (int rate : {0, 2, 4, 8}) {
    for (int mode : {0, 3}) {
      const Stream s = plain(20, 200 + static_cast<uint64_t>(rate), rate, mode);
      const Sound all = play(s);
      for (const auto& silence : kSilences) {
        Tag tag;
        tag.frames = 20;
        tag.bytes = static_cast<uint32_t>(tagFrame(s, tag).size() + s.file().size());
        tag.delay = silence[0];
        tag.padding = silence[1];
        check(join({tagFrame(s, tag), s.file()}), all.part(tag.delay + kOwnDelay, all.frames() - std::max<int64_t>(0, tag.padding - kOwnDelay)),
              "silence-" + std::to_string(rate) + std::to_string(mode) + "-" + std::to_string(tag.delay) + "-" + std::to_string(tag.padding));
      }
    }
  }
}

OM_TEST(mp3_tags_that_say_less) {
  const Stream s = plain(12, 300);
  const Sound all = play(s);
  const int64_t frame = s.spec.samples(), start = 576 + kOwnDelay, cut = 1000 - kOwnDelay;
  const auto file = [&](const Tag& t) { return join({tagFrame(s, t), s.file()}); };
  Tag tag;
  tag.frames = 12;
  for (const char* encoder : {"LAME", "Lavf58.29", "Lavc58.54"}) {
    for (const char* name : {"Xing", "Info"}) {
      tag.encoder = encoder;
      tag.name = name;
      check(file(tag), all.part(start, all.frames() - cut), std::string("tag-") + name + "-" + encoder);
    }
  }
  tag.encoder = "GOGO";
  check(file(tag), all, "tag-of-another-encoder");
  tag.encoder = "LAME";
  tag.frames = 0;
  tag.bytes = 1000000;
  check(file(tag), all.part(start), "tag-without-frames");
  tag.bytes = 0;  // no tag at all then: a frame like the others
  check(file(tag), Sound::silence(frame).then(all).part(start), "tag-without-anything");
  tag.frames = 9;  // what follows the end it gives is played
  check(file(tag), all.part(start, 9 * frame - cut).then(all.part(9 * frame)), "tag-too-short");
  tag.frames = 40;
  check(file(tag), all.part(start), "tag-too-long");
  // two files one after the other: the tag speaks of the first
  tag.frames = 12;
  tag.bytes = static_cast<uint32_t>(file(tag).size());
  std::vector<size_t> twice = without(s, {});
  twice.insert(twice.end(), twice.begin(), twice.begin() + 12);
  check(join({file(tag), s.file()}), playFrames(s, twice).part(start), "tag-of-the-first-file");
  // the other tag, of the Fraunhofer encoder
  Bytes vbri(s.bytes[0].begin(), s.bytes[0].begin() + 4);
  vbri[1] |= 1;
  vbri[2] = static_cast<uint8_t>(0x90 | (vbri[2] & 0x0C));
  vbri.resize(36);
  text(vbri, "VBRI");
  big(vbri, 1, 2);
  big(vbri, 1105, 2);
  big(vbri, 75, 2);
  big(vbri, s.file().size(), 4);
  big(vbri, 12, 4);
  vbri.resize(static_cast<size_t>(s.spec.bytes(9)));
  check(join({vbri, s.file()}), all, "tag-vbri");
}

OM_TEST(mp3_foreign_data_around_the_frames) {
  const Stream s = plain(12, 400);
  const Sound all = play(s);
  const int64_t frame = s.spec.samples(), start = 576 + kOwnDelay, end = all.frames() - (1000 - kOwnDelay);
  Tag tag;
  tag.frames = 12;
  const Bytes tagged = join({tagFrame(s, tag), s.file()});
  Bytes v1;
  text(v1, "TAGtitle");
  v1.resize(128);
  Bytes ape;
  text(ape, "APETAGEX");
  ape.insert(ape.end(), 900, 0x41);
  check(join({id3v2(2000), tagged, v1}), all.part(start, end), "id3");
  check(join({id3v2(500), id3v2(3000), tagged, ape, v1}), all.part(start, end), "id3-twice-ape");
  check(join({id3v2(100000), s.file()}), all, "id3-with-a-picture");
  check(join({Bytes(300, 0), s.file()}), all, "zeros-first");
  check(join({Bytes(300, 0x55), s.file()}), all, "noise-first");
  check(join({Bytes(300, 0), tagged}), Sound::silence(frame).then(all), "zeros-before-the-tag");
}

// FFmpeg counts the frames it cannot use, but not the ones it does not see.
OM_TEST(mp3_lost_frames) {
  const Stream s = plain(14, 500);
  const Sound all = play(s);
  const int64_t frame = s.spec.samples(), start = 576 + kOwnDelay, cut = 1000 - kOwnDelay;
  Tag tag;
  tag.frames = 14;
  const auto with = [&](const Bytes& between) { return join({tagFrame(s, tag), s.file(0, 6), between, s.file(6)}); };
  check(with(Bytes(300, 0)), all.part(start, 14 * frame - cut), "zeros-between");
  check(with(Bytes(300, 0x55)), playFrames(s, without(s, {6})).part(start, 13 * frame - cut), "noise-between");
  const Bytes lost(s.bytes[6].size(), 0x55);  // the frame after it is lost too, and takes its number
  check(join({tagFrame(s, tag), s.file(0, 6), lost, s.file(7)}), playFrames(s, without(s, {6, 7})).part(start), "frame-overwritten");
  Bytes layer2{0x55, 0xFF, 0xFD, 0xA0, 0x00};  // noise, and what looks like a frame of 626 bytes
  layer2.resize(1 + 626, 0x11);
  check(with(layer2), all.part(start, 13 * frame - cut).then(all.part(13 * frame)), "false-header-between");
  tag.delay = 4095;  // taken from the frames that are there
  check(join({tagFrame(s, tag), s.file(0, 3), Bytes(50, 0x55), s.file(3)}), playFrames(s, without(s, {3})).part(4095 + kOwnDelay, 13 * frame - cut),
        "noise-in-the-silence");
}

OM_TEST(mp3_cut_at_both_ends) {
  for (int rate : {0, 4}) {
    for (int mode : {1, 3}) {
      Spec spec;
      spec.rate = rate;
      spec.mode = mode;
      spec.frames = 16;
      spec.usual = true;
      spec.seed = 600 + static_cast<uint64_t>(rate);
      const Stream s = write(spec);
      const std::string name = "cut-" + std::to_string(rate) + std::to_string(mode) + "-";
      // the first frames count on data that are gone
      for (size_t from = 0; from < 14; from++) check(s.file(from), play(s, from), name + "from-" + std::to_string(from));
      for (size_t rest : {0, 3, 4, 20, 40}) {
        const Bytes& last = s.bytes[12];
        const Bytes file = join({s.file(0, 12), Bytes(last.begin(), last.begin() + static_cast<ptrdiff_t>(std::min(rest, last.size())))});
        keep(file, name + "to-" + std::to_string(rest));
        const Decoded d = decode(file);
        OM_CHECK(d.total == (rest < 4 ? 12 : 13) * spec.samples());
        checkStart(d, play(s, 0, 12), name + "to-" + std::to_string(rest));
      }
    }
  }
}

// (Chromium stops there: more sound is better than less, at the same place.)
OM_TEST(mp3_frame_that_makes_no_sense_is_silence) {
  for (uint64_t seed = 700; seed < 706; seed++) {
    Spec spec;
    spec.mode = seed % 2 ? 1 : 0;
    spec.usual = true;
    spec.seed = seed;
    Stream s = write(spec);
    Bytes& b = s.bytes[5];
    const size_t side = b[1] & 1 ? 4 : 6;
    b[side + 4] = 0xFF;  // more lines than there are
    for (Granule& g : {std::ref(s.frames[5].g[0][0]), std::ref(s.frames[5].g[1][0])}) g.lost = true;
    Player p(2);
    for (const Frame& f : s.frames) p.play(spec.rate, f);
    check(s.file(), p.sound(), "no-sense");
  }
}

OM_TEST(mp3_mono_and_stereo_in_one_file) {
  for (int mode : {0, 3}) {
    const Stream a = plain(8, 800, 0, mode), b = plain(8, 801, 0, 3 - mode);
    Player p(a.spec.channels());
    for (const Frame& f : a.frames) p.play(0, f);
    for (const Frame& f : b.frames) p.play(0, f);
    check(join({a.file(), b.file()}), p.sound(), mode ? "mono-then-stereo" : "stereo-then-mono");
  }
}

OM_TEST(mp3_what_is_not_read) {
  const Stream s = plain(8, 900);
  OM_CHECK(decode(s.file(0, 2)).total == 2 * s.spec.samples());
  OM_CHECK(decode(s.file(0, 1)).error == DecodeError::Unsupported);  // nothing says that it is no accident
  const auto edited = [&](uint8_t mask, uint8_t bits, size_t at) {
    Bytes b;
    for (Bytes f : s.bytes) {
      f[at] = static_cast<uint8_t>((f[at] & mask) | bits);
      append(b, f);
    }
    return b;
  };
  OM_CHECK(decode(edited(0xF9, 0x04, 1)).error == DecodeError::Unsupported);  // layer II
  OM_CHECK(decode(edited(0x0F, 0x00, 2)).error == DecodeError::Unsupported);  // free format
}

OM_TEST(mp3_damaged_at_random) {
  uint64_t seed = 1000;
  for (int rate : {0, 5, 8}) {
    for (int mode : {1, 3}) {
      Spec spec;
      spec.rate = rate;
      spec.mode = mode;
      spec.seed = seed++;
      const Stream s = write(spec);
      Tag tag;
      tag.frames = 12;
      fuzz(s.file(), 150, seed);
      fuzz(join({tagFrame(s, tag), s.file()}), 50, seed);
    }
  }
}
