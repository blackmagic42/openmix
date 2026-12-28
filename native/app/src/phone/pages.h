// The two pages served to the phones, inside the program (owner: app).
#pragma once

#include <string_view>

namespace omapp {

std::string_view remotePage();  // the console: two decks
std::string_view guestPage();   // votes and messages of the audience

}  // namespace omapp
