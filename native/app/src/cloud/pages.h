// The pages a sign-in goes through: nothing else opens in its window (owner: app).
#pragma once

#include <string>
#include <string_view>

namespace omapp {

// Host of an https address, in lower case; "" when it is written in a way that could be read as another one.
std::string secureHost(std::string_view url);
bool googleAccounts(std::string_view host);  // accounts.google.com, .fr, .co.uk, .com.br
bool soundCloudPage(const std::string& url);
bool youTubePage(const std::string& url);

}  // namespace omapp
