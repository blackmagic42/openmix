// Text that only this user of this PC can read back: the tokens of the accounts
// (owner: app). Portable interface: the Windows side is win/secret.cpp (DPAPI).
#pragma once

#include <string>
#include <string_view>

namespace omapp::sys {

std::string seal(std::string_view text);      // base64; "" when it failed
std::string unseal(std::string_view sealed);  // "" when it cannot be read back
// What the Electron version sealed: `key` is os_crypt.encrypted_key of its "Local State" file. Both in base64.
std::string unsealElectron(std::string_view key, std::string_view sealed);

}  // namespace omapp::sys
