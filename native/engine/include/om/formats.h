// Audio files the engine reads by itself (owner: decoder): WAV, AIFF, FLAC and
// MP3, each with a decoder of our own. No codec of the system and no library:
// that is what allows them to run in the engine process, and every length that
// comes from a file is checked against what the file really holds.
//
// The timeline of a track is the one Chromium gives it (decodeAudioData): the
// cue points and the beat grids of the library are seconds on that timeline.
// WAV, AIFF and FLAC have only one. For an MP3 it depends on the tag of the
// encoder: see src/formats/mp3_reader.cpp.
//
// Worker threads only. SPEC.md §7.5.
#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "om/shadow.h"

namespace om {

enum class AudioFormat : uint8_t { Unknown = 0, Wav, Aiff, Flac, Mp3 };
const char* audioFormatName(AudioFormat f) noexcept;  // "wav", "aiff", "flac", "mp3", "unknown"

// The format of a file, found in its content (never in its name).
AudioFormat detectAudioFormat(const std::string& pathUtf8);

// AIFF and AIFF-C (big and little-endian PCM 8-32 bit, float 32/64).
std::unique_ptr<IAudioFileReader> openAiffReader(const std::string& pathUtf8, DecodeError* err, std::string* message);
// FLAC (RFC 9639, 4-32 bit, up to 8 channels), with or without an ID3 tag in
// front. A damaged frame is replaced by silence: the rest keeps its place.
std::unique_ptr<IAudioFileReader> openFlacReader(const std::string& pathUtf8, DecodeError* err, std::string* message);
// MPEG audio layer III, at all its rates (8-48 kHz), but the free format. A
// damaged frame is replaced by silence, missing ones are passed over.
std::unique_ptr<IAudioFileReader> openMp3Reader(const std::string& pathUtf8, DecodeError* err, std::string* message);

// The reader of the file, whichever of these formats it holds; nullptr with
// Unsupported for any other. All of them know their exact length
// (totalFrames()) and deliver exactly that many frames.
std::unique_ptr<IAudioFileReader> openAudioReader(const std::string& pathUtf8, DecodeError* err, std::string* message);

}  // namespace om
