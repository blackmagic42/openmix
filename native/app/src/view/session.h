// The decks and the mixer as they were left (owner: app). Interface thread.
#pragma once

#include <memory>
#include <string>

#include "model/client.h"

namespace omapp {

class App;

class Session {
 public:
  explicit Session(App& app) : app_(app) {}
  ~Session() { *alive_ = false; }
  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;

  void start();   // puts the decks back when the DJ wants it
  void update();  // before each picture
  void stop();    // saves a last time
  bool restoring() const { return restoring_; }

 private:
  Json capture() const;
  void save();
  void mixer();
  void next(int d);
  void place(int d);

  App& app_;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
  Json wanted_;       // what was left, while it comes back
  std::string last_;  // what is on the disk
  double at_ = 0;
  int back_ = 0;
  bool ready_ = false, restoring_ = false;
};

}  // namespace omapp
