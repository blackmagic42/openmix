// Votes, messages and guest-search limits. Memory only, no thread of its own:
// the caller supplies milliseconds so the party can be tested without waiting.
#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "om/json.h"

namespace omapp {

struct GuestVote {
  std::string name;
  double bpm = 0;  // 0 = unknown; the JSON form uses null
  int votes = 0;
  std::string url, art;
};

struct GuestMessage {
  std::string msg;
  double at = 0;  // milliseconds, the same clock as record()
};

struct GuestSnapshot {
  std::vector<GuestVote> votes;  // most voted first, at most 60
  std::vector<GuestMessage> msgs;
};

class Requests {
 public:
  explicit Requests(std::string party = {});
  ~Requests();
  Requests(const Requests&) = delete;
  Requests& operator=(const Requests&) = delete;

  // A message or a vote was recorded and the panel should be drawn again.
  bool record(const om::json::Value& body, const std::string& address, bool local, double nowMs);
  GuestSnapshot snapshot() const;
  int count() const;  // all votes, plus the messages kept
  void clear();       // also starts a new party, so phones may vote again
  const std::string& party() const;

  // Token buckets are taken on the interface thread, before the answer is sent.
  bool takeVote(const std::string& address, double nowMs);
  bool takeSearch(const std::string& address, double nowMs);
  bool takeGlobalSearch(double nowMs);

  static std::string searchQuery(std::string_view raw);  // trimmed, at most 100 UTF-8 bytes
  static std::string searchKey(const std::string& query);
  bool cachedSearch(const std::string& key, double nowMs, om::json::Value& out);
  void cacheSearch(const std::string& key, const om::json::Value& body, double nowMs);
  void sweep(double nowMs);

  static bool trackLink(std::string_view raw);
  static bool artworkLink(std::string_view raw);
  static std::string utf8Prefix(std::string_view text, size_t longest);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace omapp
