// Sentences of the interface, in French and in English (owner: app). The table
// comes from src/js/i18n.js (tools/make-strings.js), plus what only this
// application says (text.cpp).
#pragma once

#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>

namespace omapp {

// The key itself when it is unknown. Valid forever.
std::string_view tr(std::string_view key);

// With its variables: "{n}" becomes the value given for "n".
struct TextVar {
  std::string_view name;
  std::string value;
  TextVar(std::string_view n, std::string v) : name(n), value(std::move(v)) {}
  TextVar(std::string_view n, std::string_view v) : name(n), value(v) {}
  TextVar(std::string_view n, const char* v) : name(n), value(v) {}
  TextVar(std::string_view n, int v) : name(n), value(std::to_string(v)) {}
  TextVar(std::string_view n, size_t v) : name(n), value(std::to_string(v)) {}
};
std::string tr(std::string_view key, std::initializer_list<TextVar> vars);

void setLanguage(std::string_view code);  // "fr", anything else is English
bool french();

// Without the pictogram the sentence starts with: the interface draws its own.
std::string_view plain(std::string_view sentence);
// In capitals, accents included.
std::string upper(std::string_view sentence);
// A name Windows accepts for a file or a folder; never empty.
std::string safeName(std::string_view text, size_t longest = 120);

// Numbers as the interface writes them.
std::string fixed(double v, int decimals);
std::string timeText(double seconds);  // "3:07", "1:02:03"
std::string sizeText(double bytes);    // "12.4 MB"

}  // namespace omapp
