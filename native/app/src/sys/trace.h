// Detailed traces, to understand what happened with a controller, a sound card
// or a network (owner: app). Off unless asked for: `--trace`, or the settings.
//
// They go to a file of their own, openmix-trace.log, written by a thread of its
// own: the caller only queues a line, and a disk that sleeps delays nothing.
// Never from the audio callback nor the MIDI one. No token, no address of a
// page in it: the callers give a host, a status, a size.
#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace omapp {

enum class Trace : uint8_t { Audio, Deck, Engine, Load, Midi, Phone, Cloud, Vst, Picture, Count };

constexpr uint32_t kAllTraces = (uint32_t{1} << static_cast<int>(Trace::Count)) - 1;

// "audio,midi" -> their bits; "" or "all" -> all of them; 0 = a name nobody knows.
uint32_t traceBits(std::string_view names);
std::string_view traceName(Trace kind);

// Starts, changes what is kept, or ends with 0 (everything queued is written).
void setTraces(uint32_t bits, const std::string& path);

extern std::atomic<uint32_t> traceMask;
inline bool traced(Trace kind) { return (traceMask.load(std::memory_order_relaxed) >> static_cast<int>(kind) & 1) != 0; }

void traceLine(Trace kind, std::string text);

// `make` builds the line only when it is wanted.
template <class Make>
void trace(Trace kind, Make&& make) {
  if (traced(kind)) traceLine(kind, std::forward<Make>(make)());
}

}  // namespace omapp
