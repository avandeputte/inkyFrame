// Decides which photo is on the panel and when it changes (pi/inkyframe/rotator.py). The board's loop asks
// what to draw whenever the panel is free, draws it, and says when it is done.
#pragma once
#include <stdint.h>
#include <string>

#include "store.h"

struct Job {
  enum Kind { NONE, PHOTO, NOTICE } kind = NONE;
  std::string id;          // PHOTO
  bool paired = false;     // NOTICE: "add photos" when a phone is paired, else "ready to pair"
  bool portrait = false;   // NOTICE: drawn upright ("ready to pair" always is)
  std::string key;         // what the panel shows once it is drawn
};

class Rotator {
 public:
  Rotator(Store &store, Env &env) : store_(store), env_(env) {}

  void show(const std::string &ident) { want_ = SHOW, wantId_ = ident; }
  void step(int by) { want_ = STEP, wantBy_ = by; }
  void poke() {}   // the loop looks again every turn anyway
  void skip(const std::string &failed);   // a photo that cannot be read: show the one after it
  void redraw() { onPanel_ = "\x01unknown"; }   // draw what should be there again, even if it is there

  // epoch seconds of the next change by itself, or -1 when none is coming
  int64_t nextChange(int64_t now) const;
  int64_t nextChange() const { return nextChange(env_.now()); }

  // What the panel shows, to carry across a sleep: the picture stays on the panel with the power off, so
  // a frame that wakes knows it and does not draw the same photo again.
  const std::string &onPanel() const { return onPanel_; }
  void assumeOnPanel(const std::string &key) { onPanel_ = key; }

  Job decide();                          // NONE when the panel is right as it is
  void drawn(const Job &job, bool ok);   // the panel is done with a job

 private:
  enum Want { NOTHING, SHOW, STEP };
  Store &store_;
  Env &env_;
  Want want_ = NOTHING;
  std::string wantId_;
  int wantBy_ = 0;
  std::string onPanel_ = "\x01unknown";   // a photo id, a notice key, or unknown after a start
  int64_t afterQuiet(int64_t when) const;
  std::string neighbour(const std::string &showing, int by);
};
