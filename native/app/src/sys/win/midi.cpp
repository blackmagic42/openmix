// WinMM MIDI. No WinMM call is made on the interface thread: opening, closing,
// discovery and output all live on the two threads below.
#include "sys/midi.h"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>

#include "sys/tasks.h"
#include "sys/win/win.h"

#include <mmsystem.h>

namespace omapp::sys {
namespace {

constexpr size_t kInputSlots = 4096;
static_assert((kInputSlots & (kInputSlots - 1)) == 0);

double steadySeconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Bounded multi-producer, single-consumer queue. A full queue drops a message
// rather than making a WinMM callback wait for the interface thread.
class InputQueue {
 public:
  InputQueue() {
    for (size_t i = 0; i < slots_.size(); i++) slots_[i].sequence.store(i, std::memory_order_relaxed);
  }

  bool push(const MidiMessage& message) {
    size_t pos = write_.load(std::memory_order_relaxed);
    for (;;) {
      Slot& slot = slots_[pos & (kInputSlots - 1)];
      const size_t seq = slot.sequence.load(std::memory_order_acquire);
      const intptr_t difference = static_cast<intptr_t>(seq) - static_cast<intptr_t>(pos);
      if (difference == 0) {
        if (write_.compare_exchange_weak(pos, pos + 1, std::memory_order_relaxed)) break;
      } else if (difference < 0) {
        return false;
      } else {
        pos = write_.load(std::memory_order_relaxed);
      }
    }
    Slot& slot = slots_[pos & (kInputSlots - 1)];
    slot.message = message;
    slot.sequence.store(pos + 1, std::memory_order_release);
    return true;
  }

  bool pop(MidiMessage& message) {
    size_t pos = read_.load(std::memory_order_relaxed);
    Slot& slot = slots_[pos & (kInputSlots - 1)];
    const size_t seq = slot.sequence.load(std::memory_order_acquire);
    if (static_cast<intptr_t>(seq) - static_cast<intptr_t>(pos + 1) != 0) return false;
    message = slot.message;
    slot.sequence.store(pos + kInputSlots, std::memory_order_release);
    read_.store(pos + 1, std::memory_order_relaxed);
    return true;
  }

 private:
  struct Slot {
    std::atomic<size_t> sequence{0};
    MidiMessage message;
  };
  std::array<Slot, kInputSlots> slots_;
  std::atomic<size_t> read_{0}, write_{0};
};

}  // namespace

struct MidiPorts::Impl {
  struct Input {
    int id = 0;
    HMIDIIN handle = nullptr;
    std::string name;
    bool open = false, refused = false;
    double retryAt = 0;
  };
  struct Output {
    int id = 0;
    HMIDIOUT handle = nullptr;
    std::string name;
    bool open = false, refused = false, sendReported = false;
    double retryAt = 0;
  };

  std::function<void()> wake;
  InputQueue input;
  std::thread discoveryThread, outputThread;
  std::mutex stateMutex, outputMutex, queueMutex;
  std::condition_variable discoveryCv, outputCv;
  std::vector<Input> inputs;
  std::vector<Output> outputs;
  std::vector<MidiEndpoint> published;
  std::deque<std::vector<uint8_t>> pending;
  std::atomic<uint64_t> revision{0};
  std::atomic<bool> running{false};
  std::atomic<bool> lost{false};  // an open output no longer takes messages

  // The callback has no port argument. One tiny forwarding object per input
  // supplies it while keeping the callback itself free of locks and allocation.
  struct CallbackInput {
    Impl* self = nullptr;
    int id = 0;
  };
  std::vector<std::unique_ptr<CallbackInput>> callbackInputs;

  static void CALLBACK portCallback(HMIDIIN, UINT kind, DWORD_PTR instance, DWORD_PTR first, DWORD_PTR) {
    if (kind != MIM_DATA && kind != MIM_MOREDATA) return;
    CallbackInput* const source = reinterpret_cast<CallbackInput*>(instance);
    const DWORD packed = static_cast<DWORD>(first);
    MidiMessage message;
    message.port = source->id;
    message.at = steadySeconds();
    message.status = static_cast<uint8_t>(packed & 0xff);
    message.data1 = static_cast<uint8_t>((packed >> 8) & 0xff);
    message.data2 = static_cast<uint8_t>((packed >> 16) & 0xff);
    source->self->push(message);
    if (source->self->wake) source->self->wake();
  }

  void push(const MidiMessage& message) {
    // Even logging would be a wait here. A full queue simply drops input.
    input.push(message);
  }

  void publishIfChanged() {
    std::lock_guard lock(stateMutex);
    std::vector<MidiEndpoint> next;
    next.reserve(inputs.size() + outputs.size());
    for (const Input& p : inputs) next.push_back({p.id, p.name, true, p.open});
    for (const Output& p : outputs) next.push_back({p.id, p.name, false, p.open});
    bool different = next.size() != published.size();
    for (size_t i = 0; !different && i < next.size(); i++) {
      const MidiEndpoint& a = next[i];
      const MidiEndpoint& b = published[i];
      different = a.id != b.id || a.name != b.name || a.input != b.input || a.open != b.open;
    }
    if (!different) return;
    published = std::move(next);
    revision.fetch_add(1, std::memory_order_release);
    if (wake) wake();
  }

  template <class Port>
  static bool same(const Port& p, int id, const std::string& name) { return p.id == id && p.name == name; }

  void refreshInputs(double now) {
    const UINT count = midiInGetNumDevs();
    std::vector<bool> used(inputs.size(), false);
    for (UINT id = 0; id < count; id++) {
      MIDIINCAPSW caps{};
      if (midiInGetDevCapsW(id, &caps, static_cast<UINT>(sizeof caps)) != MMSYSERR_NOERROR) continue;
      const std::string name = win::utf8(caps.szPname);
      size_t at = inputs.size();
      for (size_t i = 0; i < inputs.size(); i++) {
        if (!used[i] && same(inputs[i], static_cast<int>(id), name)) {
          at = i;
          break;
        }
      }
      if (at == inputs.size()) {
        for (size_t i = 0; i < inputs.size(); i++) {
          if (!used[i] && !inputs[i].open && inputs[i].name == name) {
            inputs[i].id = static_cast<int>(id);
            at = i;
            break;
          }
        }
      }
      if (at == inputs.size()) {
        inputs.push_back({});
        used.push_back(false);
        at = inputs.size() - 1;
        inputs[at].name = name;
        inputs[at].id = static_cast<int>(id);
      }
      used[at] = true;
      Input& p = inputs[at];
      if (p.open || now < p.retryAt) continue;
      auto source = std::make_unique<CallbackInput>(CallbackInput{this, static_cast<int>(id)});
      HMIDIIN handle = nullptr;
      const MMRESULT opened = midiInOpen(&handle, id, reinterpret_cast<DWORD_PTR>(&Impl::portCallback),
                                         reinterpret_cast<DWORD_PTR>(source.get()), CALLBACK_FUNCTION | MIDI_IO_STATUS);
      if (opened != MMSYSERR_NOERROR) {
        if (!p.refused) logLine("[midi] input REFUSED: " + p.name + " (error " + std::to_string(opened) + ")");
        p.refused = true;
        p.retryAt = now + 2;
        continue;
      }
      const MMRESULT started = midiInStart(handle);
      if (started != MMSYSERR_NOERROR) {
        midiInClose(handle);
        if (!p.refused) logLine("[midi] input REFUSED: " + p.name + " (error " + std::to_string(started) + ")");
        p.refused = true;
        p.retryAt = now + 2;
        continue;
      }
      // Replace the forwarding object only after the handle is open. Old ones
      // stay allocated until shutdown, so an in-flight callback remains valid.
      callbackInputs.push_back(std::move(source));
      p.handle = handle;
      p.open = true;
      p.refused = false;
      logLine("[midi] input OPENED: " + p.name);
    }
    for (size_t i = inputs.size(); i-- > 0;) {
      if (used[i]) continue;
      Input& p = inputs[i];
      if (p.handle) {
        midiInStop(p.handle);
        midiInReset(p.handle);
        midiInClose(p.handle);
      }
      inputs.erase(inputs.begin() + static_cast<ptrdiff_t>(i));
    }
  }

  void refreshOutputs(double now) {
    std::lock_guard lock(outputMutex);
    const UINT count = midiOutGetNumDevs();
    std::vector<bool> used(outputs.size(), false);
    for (UINT id = 0; id < count; id++) {
      MIDIOUTCAPSW caps{};
      if (midiOutGetDevCapsW(id, &caps, static_cast<UINT>(sizeof caps)) != MMSYSERR_NOERROR) continue;
      // The synthesizer of Windows is always there: the lamps would play notes.
      if (caps.wTechnology >= MOD_SYNTH && caps.wTechnology <= MOD_SWSYNTH) continue;
      const std::string name = win::utf8(caps.szPname);
      size_t at = outputs.size();
      for (size_t i = 0; i < outputs.size(); i++) {
        if (!used[i] && same(outputs[i], static_cast<int>(id), name)) {
          at = i;
          break;
        }
      }
      if (at == outputs.size()) {
        for (size_t i = 0; i < outputs.size(); i++) {
          if (!used[i] && !outputs[i].open && outputs[i].name == name) {
            outputs[i].id = static_cast<int>(id);
            at = i;
            break;
          }
        }
      }
      if (at == outputs.size()) {
        outputs.push_back({});
        used.push_back(false);
        at = outputs.size() - 1;
        outputs[at].name = name;
        outputs[at].id = static_cast<int>(id);
      }
      used[at] = true;
      Output& p = outputs[at];
      if (p.open || now < p.retryAt) continue;
      HMIDIOUT handle = nullptr;
      const MMRESULT result = midiOutOpen(&handle, id, 0, 0, CALLBACK_NULL);
      if (result != MMSYSERR_NOERROR) {
        if (!p.refused) logLine("[midi] output REFUSED: " + p.name + " (error " + std::to_string(result) + ")");
        p.refused = true;
        p.retryAt = now + 2;
        continue;
      }
      p.handle = handle;
      p.open = true;
      p.refused = false;
      p.sendReported = false;
      logLine("[midi] output OPENED: " + p.name);
    }
    for (size_t i = outputs.size(); i-- > 0;) {
      if (used[i]) continue;
      if (outputs[i].handle) midiOutClose(outputs[i].handle);
      outputs.erase(outputs.begin() + static_cast<ptrdiff_t>(i));
    }
  }

  // Unplugged and back between two looks, a controller keeps its number and its
  // name, but its old handles are dead: everything is opened again.
  void closeAll() {
    for (Input& p : inputs) {
      if (!p.handle) continue;
      midiInStop(p.handle);
      midiInReset(p.handle);
      midiInClose(p.handle);
      p.handle = nullptr;
      p.open = false;
    }
    std::lock_guard lock(outputMutex);
    for (Output& p : outputs) {
      if (p.handle) midiOutClose(p.handle);
      p.handle = nullptr;
      p.open = false;
    }
  }

  void discover() {
    double reopenAt = 0;
    while (running) {
      const double now = steadySeconds();
      if (now >= reopenAt && lost.exchange(false)) {
        reopenAt = now + 2;
        logLine("[midi] connection LOST: opening the ports again");
        closeAll();
        publishIfChanged();  // the lamps are all sent again
      }
      refreshInputs(now);
      refreshOutputs(now);
      publishIfChanged();
      std::unique_lock lock(stateMutex);
      discoveryCv.wait_for(lock, std::chrono::milliseconds(500), [this] { return !running; });
    }
  }

  struct LongMessage {
    MIDIHDR header{};
    std::vector<uint8_t> bytes;
  };

  static bool released(HMIDIOUT handle, MIDIHDR& header) {
    const double limit = steadySeconds() + 1;
    while (midiOutUnprepareHeader(handle, &header, static_cast<UINT>(sizeof header)) == MIDIERR_STILLPLAYING) {
      if (steadySeconds() > limit) return false;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
  }

  // The writer may wait for a USB packet, never for ever: a controller unplugged
  // at that very moment would keep outputMutex, and no port would be found again.
  static MMRESULT longMessage(HMIDIOUT handle, const std::vector<uint8_t>& bytes) {
    auto message = std::make_unique<LongMessage>();
    message->bytes = bytes;
    MIDIHDR& header = message->header;
    header.lpData = reinterpret_cast<LPSTR>(message->bytes.data());
    header.dwBufferLength = static_cast<DWORD>(bytes.size());
    header.dwBytesRecorded = header.dwBufferLength;
    const MMRESULT prepared = midiOutPrepareHeader(handle, &header, static_cast<UINT>(sizeof header));
    if (prepared != MMSYSERR_NOERROR) return prepared;
    const MMRESULT sent = midiOutLongMsg(handle, &header, static_cast<UINT>(sizeof header));
    if (released(handle, header)) return sent;
    midiOutReset(handle);  // gives the message back
    if (!released(handle, header)) (void)message.release();  // Windows may still read it
    return MMSYSERR_NODRIVER;
  }

  void writeOutputs() {
    for (;;) {
      std::vector<uint8_t> bytes;
      {
        std::unique_lock lock(queueMutex);
        outputCv.wait(lock, [this] { return !running || !pending.empty(); });
        if (!running && pending.empty()) return;
        bytes = std::move(pending.front());
        pending.pop_front();
      }
      std::lock_guard lock(outputMutex);
      for (Output& p : outputs) {
        if (!p.open || !p.handle) continue;
        MMRESULT result = MMSYSERR_NOERROR;
        if (bytes.size() == 3 && bytes[0] < 0xf0) {
          const DWORD packed = static_cast<DWORD>(bytes[0]) | (static_cast<DWORD>(bytes[1]) << 8) | (static_cast<DWORD>(bytes[2]) << 16);
          result = midiOutShortMsg(p.handle, packed);
        } else if (bytes.size() == 1) {
          result = midiOutShortMsg(p.handle, static_cast<DWORD>(bytes[0]));
        } else {
          result = longMessage(p.handle, bytes);
        }
        if (result == MMSYSERR_NOERROR) continue;
        if (result == MMSYSERR_NODRIVER || result == MMSYSERR_INVALHANDLE) lost = true;
        if (!p.sendReported) {
          p.sendReported = true;
          logLine("[midi] send FAILED to " + p.name + " (error " + std::to_string(result) + ")");
        }
      }
    }
  }

  void start(std::function<void()> onWake) {
    if (running) return;
    wake = std::move(onWake);
    running = true;
    discoveryThread = std::thread([this] { discover(); });
    outputThread = std::thread([this] { writeOutputs(); });
  }

  void stop() {
    if (!running) return;
    running = false;
    discoveryCv.notify_all();
    outputCv.notify_all();
    if (discoveryThread.joinable()) discoveryThread.join();
    for (Input& p : inputs) {
      if (!p.handle) continue;
      midiInStop(p.handle);
      midiInReset(p.handle);
      midiInClose(p.handle);
      p.handle = nullptr;
      p.open = false;
    }
    {
      std::lock_guard lock(outputMutex);
      for (Output& p : outputs) {
        if (p.handle) midiOutReset(p.handle);
      }
    }
    if (outputThread.joinable()) outputThread.join();
    {
      std::lock_guard lock(outputMutex);
      for (Output& p : outputs) {
        if (p.handle) midiOutClose(p.handle);
        p.handle = nullptr;
        p.open = false;
      }
    }
    pending.clear();
    callbackInputs.clear();
    wake = {};
  }
};

MidiPorts::MidiPorts() : impl_(std::make_unique<Impl>()) {}
MidiPorts::~MidiPorts() { stop(); }

void MidiPorts::start(std::function<void()> wake) { impl_->start(std::move(wake)); }
void MidiPorts::stop() { impl_->stop(); }
bool MidiPorts::next(MidiMessage& message) { return impl_->input.pop(message); }

void MidiPorts::send(const uint8_t* bytes, size_t count) {
  if (!bytes || count == 0) return;
  Impl& self = *impl_;
  std::lock_guard lock(self.queueMutex);
  if (!self.running) return;
  self.pending.emplace_back(bytes, bytes + count);
  self.outputCv.notify_one();
}

uint64_t MidiPorts::revision() const { return impl_->revision.load(std::memory_order_acquire); }
void MidiPorts::endpoints(std::vector<MidiEndpoint>& out) const {
  std::lock_guard lock(impl_->stateMutex);
  out = impl_->published;
}

}  // namespace omapp::sys
