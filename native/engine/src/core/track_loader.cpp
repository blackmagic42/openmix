// Loading of a track from its file (owner: host): see track_loader.h.
#include "track_loader.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <new>
#include <utility>

#include "analysis_json.h"
#include "om/device.h"
#include "om/formats.h"
#include "om/track_decode.h"
#include "stem_set.h"

namespace om {
namespace core {

namespace {
constexpr size_t kMaxLoads = 64;       // loads not finished yet (4 decks and their stems, with room)
constexpr size_t kMaxArrays = 8;       // loaded files whose arrays wait for a page
constexpr size_t kMaxBeats = 200000;   // imported grid: more than 20 hours at 160 BPM
constexpr double kMaxLoadId = 4294967295.0;

// A whole number between min and max (null = def).
bool whole(const json::Value& n, double min, double max, double def, double& value) {
  value = n.isNull() ? def : n.asNumber(NAN);
  return value >= min && value <= max && value == std::floor(value);
}
}  // namespace

bool parseTrackLoad(std::string_view text, TrackLoadRequest& out, std::string* err) {
  auto refuse = [&](const char* why) {
    if (err) *err = why;
    return false;
  };
  json::Value v;
  if (!json::parse(text, v, err)) return false;
  if (!v.isObject()) return refuse("a load must be an object");
  TrackLoadRequest r;
  double loadId = 0, epoch = 0, rate = 0;
  if (!whole(v["loadId"], 1, kMaxLoadId, 0, loadId)) return refuse("bad loadId");
  if (!whole(v["epoch"], 0, kMaxLoadId, 0, epoch)) return refuse("bad epoch");
  if (!whole(v["sampleRate"], 0, kPcmMaxRate, 0, rate) || (rate > 0 && rate < kPcmMinRate)) return refuse("bad sampleRate");
  r.loadId = static_cast<uint32_t>(loadId);
  r.epoch = static_cast<uint32_t>(epoch);
  r.sampleRate = static_cast<int>(rate);
  r.path = v["path"].asString();
  if (r.path.empty() || r.path.find('\0') != std::string::npos) return refuse("bad path");
  const std::string& kind = v["kind"].asString();
  r.kind = kind == "stem" ? PcmKind::Stem : (kind == "sample" ? PcmKind::Sample : PcmKind::Track);
  r.begun = v["begun"].asBool(false);
  r.bands = v["bands"].asBool(true);
  r.tempo = v["tempo"].asBool(true);
  r.key = v["key"].asBool(true);
  if (!parseTempoRange(v["range"], r.range)) return refuse("bad tempo range");
  const json::Value& beats = v["imported"];
  if (!beats.isNull()) {
    if (!beats.isArray() || beats.size() > kMaxBeats) return refuse("bad imported grid");
    r.imported.reserve(beats.size());
    for (size_t i = 0; i < beats.size(); i++) {
      const double t = beats.at(i).asNumber(NAN);
      if (!std::isfinite(t)) return refuse("bad imported grid");
      r.imported.push_back(t);
    }
  }
  out = std::move(r);
  return true;
}

bool parseStemLoad(std::string_view text, StemLoadRequest& out, std::string* err) {
  auto refuse = [&](const char* why) {
    if (err) *err = why;
    return false;
  };
  json::Value v;
  if (!json::parse(text, v, err)) return false;
  if (!v.isObject()) return refuse("a load must be an object");
  StemLoadRequest r;
  double n = 0;
  const json::Value &ids = v["loadIds"], &paths = v["paths"], &lag = v["lag"];
  if (!ids.isArray() || ids.size() != 3) return refuse("bad loadIds");
  for (size_t i = 0; i < 3; i++) {
    if (!whole(ids.at(i), 1, kMaxLoadId, 0, n)) return refuse("bad loadIds");
    r.loadIds[i] = static_cast<uint32_t>(n);
    for (size_t k = 0; k < i; k++)
      if (r.loadIds[k] == r.loadIds[i]) return refuse("bad loadIds");
  }
  if (!paths.isArray() || paths.size() != 4) return refuse("bad paths");
  for (size_t i = 0; i < 4; i++) {
    r.paths[i] = paths.at(i).asString();
    if (r.paths[i].empty() || r.paths[i].find('\0') != std::string::npos) return refuse("bad paths");
  }
  if (!whole(v["epoch"], 0, kMaxLoadId, 0, n)) return refuse("bad epoch");
  r.epoch = static_cast<uint32_t>(n);
  if (!whole(v["track"], 0, kMaxLoadId, 0, n)) return refuse("bad track");
  r.track = static_cast<uint32_t>(n);
  r.begun = v["begun"].asBool(false);
  r.aligned = !lag.isNull();
  if (!whole(lag, -kPcmMaxRate, kPcmMaxRate, 0, n)) return refuse("bad lag");
  r.lag = static_cast<int64_t>(n);
  if (!r.track && !(r.begun && r.aligned)) return refuse("no track to align to");
  out = std::move(r);
  return true;
}

TrackLoader::TrackLoader(PcmStore& pcm, Hooks hooks) : pcm_(pcm), hooks_(std::move(hooks)) {}

TrackLoader::~TrackLoader() { stop(); }

void TrackLoader::start() {
  {
    std::lock_guard<std::mutex> lk(m_);
    if (run_) return;
    run_ = true;
  }
  const unsigned decoders = std::clamp(std::thread::hardware_concurrency() / 2, 2u, 4u);
  for (unsigned i = 0; i < decoders; i++) threads_.emplace_back([this] { loop(Decode); });
  for (const Route route : {Stems, Analysis}) threads_.emplace_back([this, route] { loop(route); });
}

void TrackLoader::stop() {
  {
    std::lock_guard<std::mutex> lk(m_);
    run_ = false;
    for (const JobPtr& j : jobs_) j->cancel = true;
    for (auto& q : queue_) q.clear();
  }
  for (auto& cv : cv_) cv.notify_all();
  for (std::thread& t : threads_) t.join();
  threads_.clear();
  std::lock_guard<std::mutex> lk(m_);
  jobs_.clear();
  arrays_.clear();
}

bool TrackLoader::next(Route route, JobPtr& out) {
  std::unique_lock<std::mutex> lk(m_);
  std::deque<JobPtr>& queue = queue_[route];
  cv_[route].wait(lk, [&] { return !queue.empty() || !run_; });
  if (!run_) return false;
  out = std::move(queue.front());
  queue.pop_front();
  return true;
}

void TrackLoader::loop(Route route) {
  setWorkerThreadBackground(route != Decode);
  JobPtr job;
  while (next(route, job)) {
    run(job, route);
    job.reset();
  }
}

void TrackLoader::drain() {
  for (;;) {
    JobPtr job;
    int route = 0;
    {
      std::lock_guard<std::mutex> lk(m_);
      while (route < RouteCount && queue_[route].empty()) route++;
      if (route == RouteCount) return;
      job = std::move(queue_[route].front());
      queue_[route].pop_front();
    }
    run(job, static_cast<Route>(route));
  }
}

bool TrackLoader::post(std::string_view text, std::string* err) {
  json::Value v;
  if (!json::parse(text, v, err)) return false;
  if (v["kind"].asString() == "stems") {
    StemLoadRequest r;
    return parseStemLoad(text, r, err) && post(std::move(r), err);
  }
  TrackLoadRequest r;
  return parseTrackLoad(text, r, err) && post(std::move(r), err);
}

bool TrackLoader::post(TrackLoadRequest request, std::string* err) {
  auto job = std::make_shared<Job>();
  job->loadIds = {request.loadId};
  job->epoch = request.epoch;
  job->request = std::move(request);
  return enqueue(std::move(job), Decode, err);
}

bool TrackLoader::post(StemLoadRequest request, std::string* err) {
  auto job = std::make_shared<Job>();
  job->loadIds.assign(std::begin(request.loadIds), std::end(request.loadIds));
  job->epoch = request.epoch;
  job->stems = std::move(request);
  return enqueue(std::move(job), Stems, err);
}

bool TrackLoader::enqueue(JobPtr job, Route route, std::string* err) {
  auto refuse = [&](const char* why) {
    if (err) *err = why;
    return false;
  };
  if (!job->epoch) job->epoch = pcm_.epoch();
  if (job->epoch != pcm_.epoch()) return refuse("old connection");
  {
    std::lock_guard<std::mutex> lk(m_);
    if (jobs_.size() >= kMaxLoads) return refuse("too many loads");
    for (const JobPtr& j : jobs_)
      if (!j->cancel && std::find_first_of(j->loadIds.begin(), j->loadIds.end(), job->loadIds.begin(), job->loadIds.end()) != j->loadIds.end())
        return refuse("loadId already loading");
    jobs_.push_back(job);
    queue_[route].push_back(std::move(job));
  }
  cv_[route].notify_one();
  return true;
}

void TrackLoader::cancel(uint32_t loadId) {
  std::deque<Arrays> dropped;  // freed after the lock
  std::lock_guard<std::mutex> lk(m_);
  for (const JobPtr& j : jobs_)
    if (std::find(j->loadIds.begin(), j->loadIds.end(), loadId) != j->loadIds.end()) j->cancel = true;
  for (auto it = arrays_.begin(); it != arrays_.end(); ++it) {
    if (it->loadId != loadId) continue;
    dropped.push_back(std::move(*it));
    arrays_.erase(it);
    break;
  }
}

void TrackLoader::reset() {
  std::deque<Arrays> dropped;
  std::lock_guard<std::mutex> lk(m_);
  for (const JobPtr& j : jobs_) j->cancel = true;
  dropped.swap(arrays_);
}

bool TrackLoader::take(uint32_t loadId, TrackArray which, TrackArrayData& out) {
  if (which >= TrackArray::Count) return false;
  std::lock_guard<std::mutex> lk(m_);
  for (auto it = arrays_.begin(); it != arrays_.end(); ++it) {
    if (it->loadId != loadId) continue;
    TrackArrayData& a = it->data[static_cast<int>(which)];
    if (a.f32.empty() && a.s8.empty()) return false;
    out = std::move(a);
    a = TrackArrayData();
    if (--it->left == 0) arrays_.erase(it);
    return true;
  }
  return false;
}

void TrackLoader::finished(const JobPtr& job) {
  std::lock_guard<std::mutex> lk(m_);
  jobs_.erase(std::remove(jobs_.begin(), jobs_.end(), job), jobs_.end());
}

void TrackLoader::fail(Job& job, const char* error, const std::string& message) {
  job.analyzer.reset();
  for (const uint32_t loadId : job.loadIds) pcm_.abort(loadId, job.epoch);
  for (const uint32_t loadId : job.loadIds) {
    if (job.cancel) return;
    json::Value f = json::Value::object();
    f.set("loadId", number(loadId));
    f.set("error", json::Value::string(error));
    f.set("message", json::Value::string(message));
    hooks_.event("pcm.error", std::move(f));
  }
}

void TrackLoader::run(const JobPtr& job, Route route) {
  std::string error;
  try {
    if (hooks_.job) hooks_.job(route == Analysis ? "analysis" : (route == Stems ? "stems" : "file"), "load");
    if (route == Analysis) analyse(*job);
    else if (route == Stems) readStems(*job);
    else decode(*job);
    if (route == Decode && job->analyzer && !job->cancel) {
      std::lock_guard<std::mutex> lk(m_);
      queue_[Analysis].push_back(job);
      cv_[Analysis].notify_one();
      return;
    }
  } catch (const std::bad_alloc&) {
    error = "outOfMemory";
  } catch (const std::exception& e) {
    error = e.what();
  }
  if (!error.empty()) {
    if (route != Analysis) {
      fail(*job, error == "outOfMemory" ? "outOfMemory" : "internal", error);
    } else if (!job->cancel) {
      // the track itself is there: only its analysis is missing
      job->analyzer.reset();
      analyse(*job);
    }
  }
  finished(job);
}

void TrackLoader::decode(Job& job) {
  const TrackLoadRequest& r = job.request;
  if (job.cancel) return fail(job, "cancelled", "");
  DecodeError error = DecodeError::None;
  std::string message;
  const std::unique_ptr<IAudioFileReader> reader = openAudioReader(r.path, &error, &message);
  if (!reader) return fail(job, decodeErrorName(error), message);

  PcmInfo info;
  if (r.begun && (!pcm_.info(r.loadId, info) || info.epoch != job.epoch)) return fail(job, "notFound", "no such stream");
  const int rate = r.begun ? info.sampleRate : (r.sampleRate ? r.sampleRate : hooks_.deviceRate());
  const int64_t total = reader->totalFrames();
  const int64_t frames = total > 0 ? static_cast<int64_t>(resampledTrackFrames(static_cast<uint64_t>(total), reader->sampleRate(), rate)) : 0;
  if (frames <= 0) return fail(job, "unsupported", "empty file");
  const PcmFormat format = r.begun ? info.format : (reader->bitsPerSample() > 16 ? PcmFormat::F32 : PcmFormat::S16);
  if (!r.begun) {
    PcmDesc d;
    d.loadId = r.loadId;
    d.epoch = job.epoch;
    d.kind = r.kind;
    d.format = format;
    d.sampleRate = rate;
    d.frames = frames;
    const PcmError e = pcm_.begin(d);
    if (e != PcmError::None) return fail(job, pcmErrorName(e), "");
  } else if (info.frames != frames) {
    return fail(job, "mismatch", "the file changed");
  }
  if (r.tempo || r.key || r.bands || !r.imported.empty()) {
    TrackAnalysisOptions o;
    o.bands = r.bands;
    o.tempo = r.tempo || !r.imported.empty();
    o.key = r.key;
    job.analyzer = std::make_unique<TrackAnalyzer>(rate, o);
  }
  {
    json::Value f = json::Value::object();
    f.set("loadId", number(r.loadId));
    f.set("frames", number(static_cast<double>(frames)));
    f.set("sampleRate", number(rate));
    f.set("sourceRate", number(reader->sampleRate()));
    f.set("channels", number(reader->sourceChannels()));
    f.set("bits", number(reader->bitsPerSample()));
    f.set("format", json::Value::string(format == PcmFormat::F32 ? "f32" : "s16"));
    if (!job.cancel) hooks_.event("file.open", std::move(f));
  }

  // The stream's chunks, filled as the decoder delivers.
  std::vector<float> chunk(static_cast<size_t>(TrackBuffer::kChunkFrames) * 2);
  int64_t at = 0;
  int filled = 0;
  PcmError refused = PcmError::None;
  TrackDecodeOptions options;
  options.targetRate = rate;
  options.maxFrames = options.reserveFrames = options.exactFrames = static_cast<uint64_t>(frames);
  TrackDecodeResult result = decodeTrackStream(*reader, options, [&](const float* stereo, size_t count, uint64_t) {
    if (job.analyzer) job.analyzer->appendStereo(stereo, count);
    while (count > 0) {
      const int length = static_cast<int>(std::min<int64_t>(TrackBuffer::kChunkFrames, frames - at));
      const int n = static_cast<int>(std::min<size_t>(count, static_cast<size_t>(length - filled)));
      float* l = chunk.data() + filled;
      float* right = l + length;
      for (int i = 0; i < n; i++) {
        l[i] = stereo[2 * i];
        right[i] = stereo[2 * i + 1];
      }
      stereo += 2 * n;
      count -= static_cast<size_t>(n);
      filled += n;
      if (filled < length) break;
      refused = pcm_.write(r.loadId, at, length, 2, chunk.data(), job.epoch);
      if (refused != PcmError::None) return DecodeError::Cancelled;
      at += length;
      filled = 0;
    }
    return DecodeError::None;
  }, &job.cancel);
  if (!result.ok()) {
    // A stream dropped meanwhile (another track on the deck, a new page): nobody waits for it.
    if (refused == PcmError::NotFound || refused == PcmError::Aborted) job.cancel = true;
    return refused != PcmError::None ? fail(job, pcmErrorName(refused), "")
                                     : fail(job, decodeErrorName(result.error), result.message);
  }
  const PcmError ended = pcm_.end(r.loadId, job.epoch);
  if (ended != PcmError::None) return fail(job, pcmErrorName(ended), "");
  json::Value f = json::Value::object();
  f.set("loadId", number(r.loadId));
  if (!job.cancel) hooks_.event("pcm.done", f);
  if (job.analyzer) job.analyzer->finish();
  store(job, std::move(result.waveform));
  if (!job.cancel) hooks_.event("file.wave", std::move(f));
  if (!job.analyzer) analyse(job);
}

// Measured on the middle of the track, once its stream is there.
bool TrackLoader::measureLag(Job& job, const TrackBuffer& track, int64_t& lag) {
  lag = 0;
  StemReader files[4];
  int64_t common = track.frames;
  for (int i = 0; i < 4; i++) {
    if (!files[i].open(job.stems.paths[i], track.sampleRate, nullptr, nullptr)) return false;
    common = std::min(common, files[i].frames());
  }
  const StemWindow w = stemWindow(common, track.sampleRate);
  if (!w.frames) return true;
  using Clock = std::chrono::steady_clock;
  auto since = Clock::now();
  for (int64_t chunk = track.chunkOf(w.start), seen = -1; chunk <= track.chunkOf(w.start + w.frames - 1);) {
    if (track.chunkReady(chunk)) {
      chunk++;
      continue;
    }
    if (job.cancel) return false;
    const int64_t ready = track.readyChunks.load(std::memory_order_relaxed);
    if (ready != seen) since = Clock::now();
    else if (Clock::now() - since > std::chrono::milliseconds(hooks_.patienceMs)) return false;
    seen = ready;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  std::vector<float> reference(static_cast<size_t>(w.frames)), sum(reference.size()), stereo(reference.size() * 2);
  for (size_t i = 0; i < reference.size(); i++) {
    float right;
    track.frame(w.start + static_cast<int64_t>(i), reference[i], right);
  }
  for (StemReader& file : files) {
    if (job.cancel || !file.seek(w.start) || !file.read(stereo.data(), w.frames)) return false;
    for (size_t i = 0; i < sum.size(); i++) sum[i] += stereo[2 * i];
  }
  lag = stemLag(reference, sum, track.sampleRate, &job.cancel);
  return true;
}

void TrackLoader::readStems(Job& job) {
  const StemLoadRequest& r = job.stems;
  if (job.cancel) return fail(job, "cancelled", "");
  PcmInfo streams[3];
  if (r.begun)
    for (int s = 0; s < 3; s++)
      if (!pcm_.info(r.loadIds[s], streams[s]) || streams[s].epoch != job.epoch) return fail(job, "notFound", "no such stream");
  const std::shared_ptr<const TrackBuffer> track = r.track ? pcm_.peek(r.track) : nullptr;
  if (!track && !(r.begun && r.aligned)) return fail(job, "notFound", "the track is not loaded");
  const int rate = r.begun ? streams[0].sampleRate : track->sampleRate;

  StemReader files[4];
  int64_t frames = 0;
  for (int i = 0; i < 4; i++) {
    DecodeError error = DecodeError::None;
    std::string message;
    if (!files[i].open(r.paths[i], rate, &error, &message)) return fail(job, decodeErrorName(error), message);
    frames = std::max(frames, files[i].frames());
  }
  int64_t lag = r.lag;
  if (!r.aligned && !measureLag(job, *track, lag)) return fail(job, "internal", "the stems could not be aligned to the track");
  for (StemReader& file : files)
    if (!file.seek(lag)) return fail(job, "io", file.message());

  for (int s = 0; s < 3; s++) {
    if (r.begun) {
      if (streams[s].frames != frames || streams[s].sampleRate != rate) return fail(job, "mismatch", "the files changed");
      continue;
    }
    PcmDesc d;
    d.loadId = r.loadIds[s];
    d.epoch = job.epoch;
    d.kind = PcmKind::Stem;
    d.sampleRate = rate;
    d.frames = frames;
    const PcmError e = pcm_.begin(d);
    if (e != PcmError::None) return fail(job, pcmErrorName(e), "");
  }
  for (int s = 0; s < 3 && !job.cancel; s++) {
    json::Value f = json::Value::object();
    f.set("loadId", number(r.loadIds[s]));
    f.set("frames", number(static_cast<double>(frames)));
    f.set("sampleRate", number(rate));
    f.set("sourceRate", number(files[s].sourceRate()));
    f.set("channels", number(files[s].sourceChannels()));
    f.set("bits", number(files[s].bitsPerSample()));
    f.set("format", json::Value::string("s16"));
    f.set("lag", number(static_cast<double>(lag)));
    hooks_.event("file.open", std::move(f));
  }

  std::vector<float> stereo(static_cast<size_t>(TrackBuffer::kChunkFrames) * 2), other(stereo.size()), planar(stereo.size());
  for (int64_t at = 0; at < frames; at += TrackBuffer::kChunkFrames) {
    const int n = static_cast<int>(std::min<int64_t>(TrackBuffer::kChunkFrames, frames - at));
    for (int s = 0; s < 3; s++) {
      if (job.cancel) return fail(job, "cancelled", "");
      if (!files[s].read(stereo.data(), n)) return fail(job, "io", files[s].message());
      if (s == 2) {
        if (!files[3].read(other.data(), n)) return fail(job, "io", files[3].message());
        for (int i = 0; i < 2 * n; i++) stereo[static_cast<size_t>(i)] += other[static_cast<size_t>(i)];
      }
      for (int i = 0; i < n; i++) {
        planar[static_cast<size_t>(i)] = stereo[static_cast<size_t>(2 * i)];
        planar[static_cast<size_t>(n + i)] = stereo[static_cast<size_t>(2 * i + 1)];
      }
      const PcmError e = pcm_.write(r.loadIds[s], at, n, 2, planar.data(), job.epoch);
      if (e == PcmError::NotFound || e == PcmError::Aborted) job.cancel = true;  // dropped meanwhile: nobody waits for them
      if (e != PcmError::None) return fail(job, pcmErrorName(e), "");
    }
  }
  for (const uint32_t loadId : r.loadIds) {
    const PcmError e = pcm_.end(loadId, job.epoch);
    if (e != PcmError::None) return fail(job, pcmErrorName(e), "");
  }
  for (const uint32_t loadId : r.loadIds) {
    json::Value f = json::Value::object();
    f.set("loadId", number(loadId));
    if (!job.cancel) hooks_.event("pcm.done", std::move(f));
  }
}

void TrackLoader::store(Job& job, WaveformEnvelope wave) {
  Arrays a;
  a.loadId = job.request.loadId;
  auto put = [&](TrackArray which, std::vector<float> values) {
    if (values.empty()) return;
    a.data[static_cast<int>(which)].f32 = std::move(values);
    a.left++;
  };
  auto putFine = [&](TrackArray which, std::vector<int8_t> values) {
    if (values.empty()) return;
    a.data[static_cast<int>(which)].s8 = std::move(values);
    a.left++;
  };
  put(TrackArray::Top, std::move(wave.top));
  put(TrackArray::Bottom, std::move(wave.bottom));
  putFine(TrackArray::FineTop, std::move(wave.fineTop));
  putFine(TrackArray::FineBottom, std::move(wave.fineBottom));
  if (job.analyzer && job.request.bands) {
    BandPeaks b = job.analyzer->takeBands();
    put(TrackArray::Low, std::move(b.low));
    put(TrackArray::Mid, std::move(b.mid));
    put(TrackArray::High, std::move(b.high));
  }
  Arrays dropped;  // freed after the lock
  std::lock_guard<std::mutex> lk(m_);
  if (job.cancel || !a.left) return;
  if (arrays_.size() >= kMaxArrays) {
    dropped = std::move(arrays_.front());
    arrays_.pop_front();
  }
  arrays_.push_back(std::move(a));
}

void TrackLoader::analyse(Job& job) {
  const TrackLoadRequest& r = job.request;
  json::Value f = json::Value::object();
  f.set("loadId", number(r.loadId));
  json::Value tempo, key, imported;
  if (job.analyzer && r.tempo && !job.cancel) tempo = tempoJson(job.analyzer->tempo(r.range, &job.cancel));
  if (job.analyzer && r.key && !job.cancel) key = keyJson(job.analyzer->key());
  if (job.analyzer && !r.imported.empty() && !job.cancel) {
    const GridAlignment g = alignImportedGrid(job.analyzer->transients(), r.imported);
    imported = json::Value::object();
    imported.set("beats", list(g.beats));
    imported.set("shift", number(g.shift));
  }
  job.analyzer.reset();
  if (job.cancel) return;
  f.set("tempo", std::move(tempo));
  f.set("key", std::move(key));
  f.set("imported", std::move(imported));
  hooks_.event("file.done", std::move(f));
}

}  // namespace core
}  // namespace om
