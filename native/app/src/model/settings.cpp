#include "model/settings.h"

#include "sys/sys.h"

namespace omapp {

void Settings::open(const std::string& file) {
  file_ = file;
  constexpr size_t kLimit = 16u << 20;
  std::string text, saved, err;
  if (sys::exists(file) && !sys::readFile(file, text, kLimit)) {
    readOnly_ = true;  // there, but locked: better not to replace it
    logLine("settings: cannot be read, nothing will be written");
    return;
  }
  sys::readFile(file + ".bak", saved, kLimit);
  Json v;
  if (om::json::parse(text, v, &err) && v.isObject()) {
    values_ = std::move(v);
    if (saved != text) store();
    return;
  }
  if (!text.empty()) {
    logLine("settings: damaged (" + err + "), the file is kept aside");
    sys::copyFile(file, format("%s.damaged-%.0f", file.c_str(), sys::unixTime() * 1000));
  }
  if (!om::json::parse(saved, v, &err) || !v.isObject()) return;
  logLine("settings: taken from their backup");
  values_ = std::move(v);
  store();
}

// Both hold the same: what the DJ makes OpenMix forget is in neither.
void Settings::store() {
  for (const char* const end : {"", ".bak"}) saver_.write(file_ + end, [text = om::json::stringify(values_)] { return text; });
}

std::string Settings::text(std::string_view key, std::string_view def) const {
  const Json& v = values_[key];
  return v.isString() ? v.asString() : std::string(def);
}

void Settings::set(const std::string& key, Json v) {
  if (om::json::stringify(values_[key]) == om::json::stringify(v) && values_.has(key)) return;
  values_.set(key, std::move(v));
  if (!readOnly_ && !file_.empty()) store();
}

}  // namespace omapp
