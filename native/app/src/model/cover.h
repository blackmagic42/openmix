// The picture stored in an audio file (owner: app): ID3v2 (MP3, WAV, AIFF),
// FLAC and MP4. Reads the tags only, never the sound; any thread.
#pragma once

#include <string>

namespace omapp {

// The bytes of the JPEG or PNG file; "" when there is none.
std::string readCover(const std::string& path);

}  // namespace omapp
