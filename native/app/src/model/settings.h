// The DJ's choices, in one small JSON file and its backup (owner: app). Interface thread.
#pragma once

#include <string>
#include <string_view>

#include "model/client.h"
#include "sys/tasks.h"

namespace omapp {

class Settings {
 public:
  explicit Settings(Saver& saver) : saver_(saver) {}
  void open(const std::string& file);

  bool flag(std::string_view key, bool def) const { return values_[key].asBool(def); }
  double number(std::string_view key, double def) const { return values_[key].asNumber(def); }
  std::string text(std::string_view key, std::string_view def = {}) const;
  const Json& json(std::string_view key) const { return values_[key]; }

  void set(const std::string& key, Json v);
  void setFlag(const std::string& key, bool v) { set(key, Json::boolean(v)); }
  void setNumber(const std::string& key, double v) { set(key, Json::number(v)); }
  void setText(const std::string& key, const std::string& v) { set(key, Json::string(v)); }

 private:
  void store();

  Saver& saver_;
  std::string file_;
  Json values_ = Json::object();
  bool readOnly_ = false;
};

}  // namespace omapp
