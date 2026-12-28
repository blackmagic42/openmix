#include "model/client.h"

#include <cmath>

#include "sys/tasks.h"
#include "sys/trace.h"

namespace omapp {

Cmd::Cmd(std::string_view name) : name_(name) {
  text_ = "{\"cmd\":";
  om::json::appendQuoted(text_, name);
}

void Cmd::key(std::string_view k) {
  text_ += ',';
  om::json::appendQuoted(text_, k);
  text_ += ':';
}

Cmd& Cmd::num(std::string_view k, double v) {
  if (!std::isfinite(v)) bad_ = true;
  key(k);
  om::json::appendNumber(text_, v);
  return *this;
}

Cmd& Cmd::numOrNull(std::string_view k, double v) {
  if (std::isnan(v)) return raw(k, "null");
  return num(k, v);
}

Cmd& Cmd::str(std::string_view k, std::string_view v) {
  key(k);
  om::json::appendQuoted(text_, v);
  return *this;
}

Cmd& Cmd::flag(std::string_view k, bool v) { return raw(k, v ? "true" : "false"); }

Cmd& Cmd::raw(std::string_view k, std::string_view json) {
  key(k);
  text_ += json;
  return *this;
}

std::string numbers(const std::vector<double>& v) {
  std::string s = "[";
  for (size_t i = 0; i < v.size(); i++) {
    if (i) s += ',';
    om::json::appendNumber(s, v[i]);
  }
  return s + "]";
}

bool EngineClient::start(const om::EngineOptions& options, std::function<void()> wake, std::string* err) {
  wake_ = std::move(wake);
  engine_ = std::make_unique<om::Engine>(options);
  engine_->setEventSink([this](std::string_view json) { sink(json); });
  if (!engine_->start(err)) {
    engine_.reset();
    return false;
  }
  send(Cmd("hello").num("protocol", 2).str("client", "openmix-app").flag("reset", true));
  // The state is read directly: the event that carries it is of no use here.
  send(Cmd("engine.config").num("stateHz", 1));
  flush();
  return true;
}

void EngineClient::stop() {
  if (!engine_) return;
  flush();
  engine_->stop();
  engine_.reset();
}

void EngineClient::append(const Cmd& c, uint32_t id) {
  trace(Trace::Deck, [&] { return c.text_ + '}'; });
  batch_ += batch_.empty() ? '[' : ',';
  batch_ += c.text_;
  batch_ += ",\"seq\":" + std::to_string(++seq_);
  if (id) batch_ += ",\"id\":" + std::to_string(id);
  batch_ += '}';
}

uint32_t EngineClient::send(const Cmd& c) {
  if (c.bad_) {
    logLine("engine: dropped, not a number: " + c.text_);
    return seq_;
  }
  append(c, 0);
  return seq_;
}

uint32_t EngineClient::request(const Cmd& c, Reply done, double timeoutSec) {
  const uint32_t id = nextId_++;
  pending_[id] = {std::move(done), now() + timeoutSec};
  if (c.bad_) {
    logLine("engine: dropped, not a number: " + c.text_);
    failed({id}, "invalid");
    return seq_;
  }
  append(c, id);
  batchIds_.push_back(id);
  return seq_;
}

void EngineClient::flush() {
  if (!engine_) return;
  if (!batch_.empty()) {
    batch_ += ']';
    outbox_.push_back({std::move(batch_), std::move(batchIds_), 0});
    batch_.clear();
    batchIds_.clear();
  }
  size_t sent = 0;
  for (; sent < outbox_.size(); sent++) {
    Message& m = outbox_[sent];
    std::string err;
    const om::CommandResult r = engine_->command(m.text, &err);
    if (r == om::CommandResult::Full && ++m.tries < 300) break;  // sent again next time; those behind keep their place
    if (r != om::CommandResult::Ok) {
      if (r == om::CommandResult::Full) err = "full";
      logLine("engine: message refused (" + err + "): " + m.text.substr(0, 500));
      failed(m.ids, err);
    }
  }
  outbox_.erase(outbox_.begin(), outbox_.begin() + static_cast<std::ptrdiff_t>(sent));
}

void EngineClient::failed(const std::vector<uint32_t>& ids, const std::string& error) {
  std::lock_guard<std::mutex> lock(m_);
  for (uint32_t id : ids) {
    Json v = Json::object();
    v.set("ev", Json::string("reply"));
    v.set("id", Json::number(id));
    v.set("ok", Json::boolean(false));
    v.set("error", Json::string(error));
    events_.push_back(om::json::stringify(v));
  }
}

void EngineClient::sink(std::string_view json) {
  constexpr std::string_view kState = "{\"ev\":\"state\"";
  constexpr std::string_view kBeat = "{\"ev\":\"hb\"";
  if (json.substr(0, kState.size()) == kState || json.substr(0, kBeat.size()) == kBeat) return;
  bool first;
  {
    std::lock_guard<std::mutex> lock(m_);
    first = events_.empty();
    events_.emplace_back(json);
  }
  if (first && wake_) wake_();
}

void EngineClient::poll(const Event& onEvent) {
  std::vector<std::string> events;
  {
    std::lock_guard<std::mutex> lock(m_);
    events.swap(events_);
  }
  for (const std::string& text : events) {
    trace(Trace::Engine, [&] { return text; });
    Json v;
    std::string err;
    if (!om::json::parse(text, v, &err)) continue;
    const std::string name = v["ev"].asString();
    if (name != "reply") {
      onEvent(name, v);
      continue;
    }
    const auto it = pending_.find(static_cast<uint32_t>(v["id"].asNumber(0)));
    if (it == pending_.end()) continue;
    const Reply done = std::move(it->second.done);
    pending_.erase(it);
    if (done) done(v);
  }
  if (pending_.empty()) return;
  const double t = now();
  std::vector<uint32_t> late;
  for (auto& [id, p] : pending_) {
    if (t <= p.deadline) continue;
    p.deadline = t + 1e9;
    late.push_back(id);
  }
  if (!late.empty()) failed(late, "timeout");
}

bool EngineClient::refresh() {
  if (!engine_ || !engine_->readState(state_)) return hasState_;
  hasState_ = state_.epoch == engine_->epoch();
  return hasState_;
}

}  // namespace omapp
