// Which reader for which file (owner: decoder): see om/formats.h.
#include "om/formats.h"

#include <cstring>

#include "byte_source.h"
#include "mp3.h"

namespace om {

const char* audioFormatName(AudioFormat f) noexcept {
  switch (f) {
    case AudioFormat::Wav: return "wav";
    case AudioFormat::Aiff: return "aiff";
    case AudioFormat::Flac: return "flac";
    case AudioFormat::Mp3: return "mp3";
    case AudioFormat::Unknown: break;
  }
  return "unknown";
}

namespace {

AudioFormat detect(formats::ByteSource& in) {
  if (!in.seek(formats::id3v2Size(in))) return AudioFormat::Unknown;
  const size_t have = in.need(12);
  const uint8_t* h = in.data();
  const auto is = [&](size_t at, const char* name) { return have >= at + 4 && std::memcmp(h + at, name, 4) == 0; };
  if (is(0, "fLaC")) return AudioFormat::Flac;
  if ((is(0, "RIFF") || is(0, "RF64") || is(0, "BW64")) && is(8, "WAVE")) return AudioFormat::Wav;
  if (is(0, "FORM") && (is(8, "AIFF") || is(8, "AIFC"))) return AudioFormat::Aiff;
  // An MP3 has no signature, only frames. The other formats that have one are
  // not searched for them.
  if (is(0, "RIFF") || is(0, "OggS") || is(4, "ftyp") || is(0, "\x1A\x45\xDF\xA3") || is(0, "\x30\x26\xB2\x75")) return AudioFormat::Unknown;
  return formats::mp3::findStart(in, in.tell()) >= 0 ? AudioFormat::Mp3 : AudioFormat::Unknown;
}

}  // namespace

AudioFormat detectAudioFormat(const std::string& pathUtf8) {
  formats::ByteSource in;
  return in.open(pathUtf8, nullptr, nullptr) ? detect(in) : AudioFormat::Unknown;
}

std::unique_ptr<IAudioFileReader> openAudioReader(const std::string& pathUtf8, DecodeError* err, std::string* message) {
  AudioFormat format = AudioFormat::Unknown;
  {
    formats::ByteSource in;
    if (!in.open(pathUtf8, err, message)) return nullptr;
    format = detect(in);
  }
  switch (format) {
    case AudioFormat::Wav: return openWavReader(pathUtf8, err, message);
    case AudioFormat::Aiff: return openAiffReader(pathUtf8, err, message);
    case AudioFormat::Flac: return openFlacReader(pathUtf8, err, message);
    case AudioFormat::Mp3: return openMp3Reader(pathUtf8, err, message);
    default: break;
  }
  if (err) *err = DecodeError::Unsupported;
  if (message) *message = "not a format the engine reads";
  return nullptr;
}

}  // namespace om
