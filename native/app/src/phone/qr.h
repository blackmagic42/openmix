// QR codes for the guest address: byte mode, correction M, versions 1 to 10.
// No image library is needed; the view draws the modules as whole pixels.
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace omapp {

struct QrCode {
  int version = 0;
  int mask = 0;
  int size = 0;
  std::vector<uint8_t> modules;  // row-major, 1 = dark, no quiet zone

  bool dark(int x, int y) const {
    return x >= 0 && y >= 0 && x < size && y < size && modules[static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)] != 0;
  }
};

// Empty when the text does not fit. mask = 0..7 forces one; otherwise the
// standard penalty rules choose it.
std::optional<QrCode> qrEncode(std::string_view utf8, std::optional<int> mask = std::nullopt);

}  // namespace omapp
