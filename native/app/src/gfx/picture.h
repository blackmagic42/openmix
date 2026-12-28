// Pictures: PNG out, any usual format in (owner: app). Any thread; the codecs
// are the ones of the system (win/png.cpp). Paths are UTF-8.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace omapp {

// Writes a BGRA picture (top down, alpha ignored) as a PNG file.
bool writePng(const std::string& path, const uint8_t* bgra, int width, int height, std::string* err);

// Decodes a JPEG, PNG, GIF, BMP or WebP picture into a `side` x `side` RGBA
// square: the picture is cropped to its centre.
bool decodePicture(const uint8_t* data, size_t size, int side, std::vector<uint8_t>& rgba);

// ... as it is, colours not premultiplied.
bool decodePixels(const uint8_t* data, size_t size, int* width, int* height, std::vector<uint8_t>& rgba);

}  // namespace omapp
