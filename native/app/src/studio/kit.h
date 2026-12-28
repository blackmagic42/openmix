// The drum kit that comes with the Studio: eight sounds made here, no file
// (owner: app). Port of src/js/seq-kit.js.
#pragma once

#include <array>
#include <string_view>

#include "model/sound.h"

namespace omapp::studio {

constexpr std::array<std::string_view, 8> kKitSounds{"kick", "snare", "clap", "hat", "openhat", "tom", "rim", "shaker"};

// 48 kHz, one channel; a few milliseconds of work. Null for an unknown name.
SoundPtr makeKitSound(std::string_view id);

}  // namespace omapp::studio
