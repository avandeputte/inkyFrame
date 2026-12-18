// What a button asks for, told from how long it is held. No pins here: the board reads the line and says
// when it goes down and comes up. (pi/inkyframe/buttons.py Hold, in milliseconds.)
//
// Let go within two seconds it is a press; let go after two seconds it asks for pairing; at ten seconds,
// still down, it asks for a reset, without waiting for the release. A finger that slips for an instant
// (under LET_GO) still holds, which is why a press is only known LET_GO after the button came up.
#pragma once
#include <stdint.h>

struct Hold {
  enum Asked { NOTHING, PRESS, PAIR, RESET };
  static const uint32_t PAIR_HOLD = 2000, RESET_HOLD = 10000, LET_GO = 300;

  bool isDown = false, isUp = false;
  uint32_t down = 0, up = 0;

  // Whether a hold is under way: tick has work to do.
  bool watching() const { return isDown; }

  void edge(bool pressed, uint32_t now) {
    if (pressed) {
      if (!isDown) {
        isDown = true;
        down = now;
      }
      isUp = false;
    } else if (isDown && !isUp) {
      isUp = true;
      up = now;
    }
  }

  Asked tick(uint32_t now) {
    if (!isDown) return NOTHING;
    if (isUp) {
      if (now - up < LET_GO) return NOTHING;
      uint32_t held = up - down;
      isDown = isUp = false;
      return held >= PAIR_HOLD ? PAIR : PRESS;
    }
    if (now - down >= RESET_HOLD) {
      isDown = false;   // still down: its release finds nothing to end
      return RESET;
    }
    return NOTHING;
  }
};
