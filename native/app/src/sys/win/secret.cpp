// DPAPI: the key belongs to the Windows session, this program never sees it.
#include "sys/secret.h"

#include "sys/win/win.h"

#include <bcrypt.h>
#include <dpapi.h>

#include <cstdint>
#include <cstring>
#include <vector>

namespace omapp::sys {

namespace {

constexpr char kLetters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string toBase64(const uint8_t* bytes, size_t size) {
  std::string out;
  out.reserve((size + 2) / 3 * 4);
  for (size_t i = 0; i < size; i += 3) {
    const size_t left = size - i;
    const uint32_t v = (static_cast<uint32_t>(bytes[i]) << 16) | (left > 1 ? static_cast<uint32_t>(bytes[i + 1]) << 8 : 0u) |
                       (left > 2 ? static_cast<uint32_t>(bytes[i + 2]) : 0u);
    out += kLetters[v >> 18];
    out += kLetters[(v >> 12) & 63];
    out += left > 1 ? kLetters[(v >> 6) & 63] : '=';
    out += left > 2 ? kLetters[v & 63] : '=';
  }
  return out;
}

bool fromBase64(std::string_view text, std::vector<uint8_t>& out) {
  if (text.empty() || text.size() % 4) return false;
  while (!text.empty() && text.back() == '=') text.remove_suffix(1);
  uint32_t v = 0;
  int bits = 0;
  for (const char c : text) {
    const int digit = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
    if (digit < 0) return false;
    v = (v << 6) | static_cast<uint32_t>(digit);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<uint8_t>(v >> bits));
    }
  }
  return true;
}

DATA_BLOB blob(const void* bytes, size_t size) {
  return {static_cast<DWORD>(size), static_cast<BYTE*>(const_cast<void*>(bytes))};
}

// Another program of this session cannot read our texts by accident.
DATA_BLOB ours() {
  static constexpr char kOurs[] = "OpenMix accounts 1";
  return blob(kOurs, sizeof kOurs);
}

}  // namespace

std::string seal(std::string_view text) {
  if (text.empty()) return {};
  DATA_BLOB in = blob(text.data(), text.size()), entropy = ours(), out{};
  if (!CryptProtectData(&in, L"OpenMix", &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return {};
  std::string sealed = toBase64(out.pbData, out.cbData);
  LocalFree(out.pbData);
  return sealed;
}

std::string unseal(std::string_view sealed) {
  std::vector<uint8_t> bytes;
  if (!fromBase64(sealed, bytes) || bytes.empty()) return {};
  DATA_BLOB in = blob(bytes.data(), bytes.size()), entropy = ours(), out{};
  if (!CryptUnprotectData(&in, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return {};
  std::string text(reinterpret_cast<const char*>(out.pbData), out.cbData);
  SecureZeroMemory(out.pbData, out.cbData);
  LocalFree(out.pbData);
  return text;
}

// Chromium's format: "DPAPI" + the protected key; "v10" + a nonce of 12 bytes + the text in AES-256-GCM + a tag of 16 bytes.
std::string unsealElectron(std::string_view key, std::string_view sealed) {
  constexpr size_t kMark = 5, kVersion = 3, kNonce = 12, kTag = 16;
  std::vector<uint8_t> wrapped, bytes;
  if (!fromBase64(key, wrapped) || wrapped.size() <= kMark || std::memcmp(wrapped.data(), "DPAPI", kMark) != 0) return {};
  if (!fromBase64(sealed, bytes) || bytes.size() <= kVersion + kNonce + kTag || std::memcmp(bytes.data(), "v10", kVersion) != 0) return {};
  DATA_BLOB in = blob(wrapped.data() + kMark, wrapped.size() - kMark), plain{};
  if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &plain)) return {};

  std::string text(bytes.size() - kVersion - kNonce - kTag, '\0');
  BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO mode;
  BCRYPT_INIT_AUTH_MODE_INFO(mode);
  mode.pbNonce = bytes.data() + kVersion;
  mode.cbNonce = kNonce;
  mode.pbTag = bytes.data() + bytes.size() - kTag;
  mode.cbTag = kTag;
  BCRYPT_ALG_HANDLE aes = nullptr;
  BCRYPT_KEY_HANDLE opened = nullptr;
  ULONG size = 0;
  wchar_t gcm[] = BCRYPT_CHAIN_MODE_GCM;
  const bool ok = BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&aes, BCRYPT_AES_ALGORITHM, nullptr, 0)) &&
                  BCRYPT_SUCCESS(BCryptSetProperty(aes, BCRYPT_CHAINING_MODE, reinterpret_cast<PUCHAR>(gcm), sizeof gcm, 0)) &&
                  BCRYPT_SUCCESS(BCryptGenerateSymmetricKey(aes, &opened, nullptr, 0, plain.pbData, plain.cbData, 0)) &&
                  BCRYPT_SUCCESS(BCryptDecrypt(opened, bytes.data() + kVersion + kNonce, static_cast<ULONG>(text.size()), &mode, nullptr, 0,
                                               reinterpret_cast<PUCHAR>(text.data()), static_cast<ULONG>(text.size()), &size, 0));
  if (opened) BCryptDestroyKey(opened);
  if (aes) BCryptCloseAlgorithmProvider(aes, 0);
  SecureZeroMemory(plain.pbData, plain.cbData);
  LocalFree(plain.pbData);
  return ok && size == text.size() ? text : std::string();
}

}  // namespace omapp::sys
