// The frame's side of docs/PROTOCOL.md without the radio (pi/inkyframe/service.py): bytes in from RX and
// DATA, fragments out to TX.
#pragma once
#include <stdint.h>
#include <map>
#include <string>
#include <vector>

#include "env.h"
#include "rotator.h"
#include "store.h"

#define FRAME_VERSION "0.7.1"

class Service {
 public:
  Service(Store &store, Rotator &rotator, Env &env, const char *hw) : store_(store), rotator_(rotator), env_(env), hw_(hw) {}
  void begin();

  void openPairing();
  bool pairingOpen();
  void reset();   // button A (or D) held ten seconds

  void onRx(const uint8_t *data, size_t n);
  void onData(const uint8_t *data, size_t n);
  void disconnected();   // the phone went away: drop what was half sent

  // Store an uploaded photo file (Bluetooth or hotspot). Returns nullptr, or an error code. Sets ident and had.
  const char *keep(const uint8_t *data, size_t n, std::string &ident, bool &had);

  bool clockSet = false;

 private:
  struct Upload {
    size_t size = 0;
    std::string sha;
    uint8_t *data = nullptr;
    size_t got = 0;
    bool broken = false;
  };
  Store &store_;
  Rotator &rotator_;
  Env &env_;
  const char *hw_;
  int mtu_ = 20;
  std::string session_;
  std::map<std::string, int64_t> lastN_;
  uint32_t pairingUntil_ = 0;
  bool pairingOpen_ = false;
  std::vector<uint8_t> incoming_;
  bool joining_ = false, incomingEncrypted_ = false;
  Upload upload_;
  uint8_t *scratch_ = nullptr;   // photo::FRAME_BYTES, to check a photo before it is kept

  void newSession();
  void dropUpload();
  void message(const uint8_t *body, size_t n, bool encrypted);
  void reply(const std::string &json, const uint8_t *key, const std::string &kid, const std::vector<uint8_t> *blob);
  friend struct Handlers;
};
