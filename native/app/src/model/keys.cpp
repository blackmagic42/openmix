#include "model/keys.h"

#include <algorithm>
#include <cmath>

namespace omapp {

namespace {
const char* const kMajor[12] = {"C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
const char* const kMinor[12] = {"Cm", "C#m", "Dm", "Ebm", "Em", "Fm", "F#m", "Gm", "G#m", "Am", "Bbm", "Bm"};

bool known(int code) { return code >= 0 && code < 24; }

// Number on the wheel: the relative major of a minor key has the same one (C major = 8B).
int wheel(int code) {
  const int major = code >= 12 ? (code % 12 + 3) % 12 : code % 12;
  return (major * 7 % 12 + 7) % 12 + 1;
}
}  // namespace

const char* keyName(int code) {
  if (!known(code)) return "";
  return code >= 12 ? kMinor[code % 12] : kMajor[code];
}

std::string camelotLabel(int code) {
  if (!known(code)) return {};
  return std::to_string(wheel(code)) + (code >= 12 ? "A" : "B");
}

int shiftKey(int code, double semitones) {
  if (!known(code)) return code;
  const int step = static_cast<int>(std::floor(semitones + 0.5));
  return ((code % 12 + step) % 12 + 12) % 12 + (code >= 12 ? 12 : 0);
}

int keyDistance(int a, int b) {
  if (!known(a) || !known(b)) return -1;
  const int d = (wheel(a) - wheel(b) + 12) % 12;
  const int dn = std::min(d, 12 - d);
  if ((a >= 12) == (b >= 12)) return std::min(dn, 3);
  return dn == 0 ? 1 : (dn == 1 ? 2 : 3);
}

HeardKey heardKey(int musicKey, int keyShift, bool keylock, double tempo) {
  if (!known(musicKey)) return {};
  double semis = keyShift;
  if (!keylock && tempo > 0) semis += 12 * std::log2(tempo);
  const double r = std::floor(semis + 0.5);
  return {shiftKey(musicKey, r), static_cast<int>(std::floor((semis - r) * 100 + 0.5))};
}

}  // namespace omapp
