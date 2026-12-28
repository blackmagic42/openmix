#include "cloud/pages.h"

#include <algorithm>

#include "sys/sys.h"

namespace omapp {

namespace {

constexpr size_t kNone = std::string_view::npos;

bool of(std::string_view host, std::string_view domain) {
  return host == domain || (host.size() > domain.size() && host.ends_with(domain) && host[host.size() - domain.size() - 1] == '.');
}

bool country(std::string_view s) {
  return s.size() == 2 && std::all_of(s.begin(), s.end(), [](char c) { return c >= 'a' && c <= 'z'; });
}

}  // namespace

std::string secureHost(std::string_view url) {
  if (!url.starts_with("https://") || url.find_first_of("\\\r\n\t ") != kNone) return {};
  url.remove_prefix(8);
  const std::string host = sys::lower(std::string(url.substr(0, url.find_first_of("/?#"))));
  return host.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-") == kNone ? host : std::string();
}

bool googleAccounts(std::string_view host) {
  constexpr std::string_view kStart = "accounts.google.";
  if (!host.starts_with(kStart)) return false;
  host.remove_prefix(kStart.size());
  const size_t dot = host.find('.');
  if (dot == kNone) return host == "com" || country(host);
  const std::string_view first = host.substr(0, dot);
  return (first == "com" || first == "co") && country(host.substr(dot + 1));
}

bool soundCloudPage(const std::string& url) {
  const std::string host = secureHost(url);
  return of(host, "soundcloud.com") || of(host, "facebook.com") || googleAccounts(host) || host == "appleid.apple.com" || host == "idmsa.apple.com" ||
         host == "account.apple.com";
}

bool youTubePage(const std::string& url) {
  const std::string host = secureHost(url);
  return of(host, "youtube.com") || of(host, "google.com") || googleAccounts(host);
}

}  // namespace omapp
