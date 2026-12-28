// The engine as the interface sees it: commands out, events and state in
// (owner: app).
//
// The engine runs in this process. The commands written during one gesture
// leave together, as one atomic message applied in the same audio block; the
// state is a lock-free copy read at every frame; the events come from the
// engine's threads and are handled on the interface thread.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "om/engine.h"
#include "om/json.h"

namespace omapp {

using Json = om::json::Value;

// One command: {"cmd": name, ...}.
class Cmd {
 public:
  explicit Cmd(std::string_view name);
  Cmd& num(std::string_view key, double v);        // finite: one bad number would make the engine refuse the whole message
  Cmd& numOrNull(std::string_view key, double v);  // NaN = null
  Cmd& str(std::string_view key, std::string_view v);
  Cmd& flag(std::string_view key, bool v);
  Cmd& raw(std::string_view key, std::string_view json);

 private:
  friend class EngineClient;
  void key(std::string_view k);
  std::string text_;
  std::string name_;
  bool bad_ = false;
};

// "[0.5,1,1.5]"
std::string numbers(const std::vector<double>& v);

class EngineClient {
 public:
  using Reply = std::function<void(const Json& reply)>;                           // reply["ok"]
  using Event = std::function<void(const std::string& name, const Json& event)>;

  EngineClient() = default;
  ~EngineClient() { stop(); }

  // `wake` is called on an engine thread when an event waits.
  bool start(const om::EngineOptions& options, std::function<void()> wake, std::string* err);
  void stop();
  om::Engine* engine() { return engine_.get(); }

  double now() const { return engine_ ? engine_->now() : 0; }

  // Adds a command to the message being written; returns its sequence number.
  uint32_t send(const Cmd& c);
  uint32_t request(const Cmd& c, Reply done, double timeoutSec = 10);
  // Sends the message: at the end of every gesture and of every frame.
  void flush();

  // Delivers the events and the replies (interface thread).
  void poll(const Event& onEvent);
  // Reads the latest snapshot of the audio thread; false before the first one.
  bool refresh();
  const om_state& state() const { return state_; }

 private:
  struct Pending {
    Reply done;
    double deadline;
  };
  struct Message {
    std::string text;
    std::vector<uint32_t> ids;  // its requests
    int tries = 0;
  };
  void append(const Cmd& c, uint32_t id);
  void sink(std::string_view json);
  void failed(const std::vector<uint32_t>& ids, const std::string& error);

  std::unique_ptr<om::Engine> engine_;
  std::function<void()> wake_;
  std::string batch_;
  std::vector<uint32_t> batchIds_;
  std::vector<Message> outbox_;  // more than the last one when the engine's queue was full
  uint32_t seq_ = 0;
  uint32_t nextId_ = 1;
  std::map<uint32_t, Pending> pending_;
  om_state state_{};
  bool hasState_ = false;

  std::mutex m_;
  std::vector<std::string> events_;  // guarded by m_
};

}  // namespace omapp
