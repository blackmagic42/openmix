// Musical keys: names, Camelot wheel, harmonic distance; port of the notation
// part of src/js/key.js (owner: app).
#pragma once

#include <string>
#include <string_view>

namespace omapp {

// 0..11 = C..B major, 12..23 = C..B minor.
constexpr int kNoKey = -1;

const char* keyName(int code);         // "F#m", "" when unknown
std::string camelotLabel(int code);    // "11A", "" when unknown
int shiftKey(int code, double semitones);
int keyDistance(int a, int b);         // 0 same, 1 neighbour or relative, 2 "energy", 3 clash, -1 unknown

// The key a deck is heard in: its transposition, and the tempo without keylock.
struct HeardKey {
  int code = kNoKey;
  int cents = 0;  // distance from the note in tune, -50..50
};
HeardKey heardKey(int musicKey, int keyShift, bool keylock, double tempo);

}  // namespace omapp
