// USB-MIDI ports. The WinMM side only time-stamps and queues input; all the
// messages are consumed on the interface thread (owner: controllers).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace omapp::sys {

struct MidiMessage {
  int port = 0;             // operating-system input port
  double at = 0;            // steady-clock seconds, stamped in the WinMM callback
  uint8_t status = 0;
  uint8_t data1 = 0;
  uint8_t data2 = 0;
};

struct MidiEndpoint {
  int id = 0;
  std::string name;
  bool input = false;
  bool open = false;
};

class MidiPorts {
 public:
  MidiPorts();
  ~MidiPorts();
  MidiPorts(const MidiPorts&) = delete;
  MidiPorts& operator=(const MidiPorts&) = delete;

  void start(std::function<void()> wake);
  void stop();
  bool next(MidiMessage& message);  // false when the queue is empty
  void send(const uint8_t* bytes, size_t count);  // every open output, in call order

  uint64_t revision() const;  // changes when a port or its open state changes
  void endpoints(std::vector<MidiEndpoint>& out) const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace omapp::sys
