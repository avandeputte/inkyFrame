// What the frame keeps: photo files, the order they show in, settings and the paired phones.
// The same state.json as the Raspberry Pi version (pi/inkyframe/store.py).
#pragma once
#include <stdint.h>
#include <string>
#include <vector>

#include "ArduinoJson.h"
#include "env.h"

struct Settings {
  std::string name = "inkyFrame";  // Store::begin puts the frame's own name here, see Store::ownName
  int interval = 60;               // minutes
  std::string order = "sequence";  // or "shuffle"
  bool quiet = false;
  int quietFrom = 0, quietTo = 0;  // minutes after midnight
  std::string hang = "landscape";  // or "portrait"
  bool paused = false;
  bool batteryText = false;        // the battery level in small print on the picture
};

struct PhotoEntry {
  std::string id;
  int64_t t;  // added
  uint32_t s; // bytes
};

struct PhoneEntry {
  std::string kid, key, name;  // key as 64 hex digits
  int64_t t;
};

class Store {
 public:
  static const size_t PHONES_MAX = 8;

  // state.json in stateDir; photo files in photosDir (the card, or the board's own flash)
  Store(Env &env, const std::string &stateDir, const std::string &photosDir);
  void begin();   // read state.json and put it right with the files there
  bool save();

  std::string id;
  // The last four characters of the frame's id, in capitals: what tells this frame from the next one.
  std::string tag() const;
  // What this frame is called until somebody gives it a name, and always over Bluetooth and on its pairing screen:
  // inkyFrame and its tag, such as "inkyFrame 336E", so that frames side by side can be told apart.
  std::string ownName() const;
  Settings settings;
  std::vector<PhoneEntry> phones;
  std::vector<PhotoEntry> photos;  // in show order
  std::string showing;             // empty: nothing
  int64_t changed = 0;             // when the panel last changed
  int tz = 0;                      // minutes east of UTC
  std::vector<std::string> queue;  // what is left of a shuffle round

  // settings: takes every key of a JSON object, or none and returns the key that is wrong
  bool set(JsonObjectConst changes, std::string &wrong);

  std::string path(const std::string &ident) const;
  bool has(const std::string &ident) const;
  int index(const std::string &ident) const;
  uint64_t free() const;
  // a whole photo file, into memory from bigAlloc (the caller frees it with bigFree); nullptr when missing
  uint8_t *read(const std::string &ident, size_t &n) const;
  // up to length bytes from start; returns the file's size, or -1 when missing
  long part(const std::string &ident, size_t start, size_t length, std::vector<uint8_t> &out) const;

  enum AddResult { ADDED, HAD, BAD_PHOTO, FULL, FAILED };
  // check (scratch holds photo::FRAME_BYTES) and keep a photo file
  AddResult add(const uint8_t *data, size_t n, uint8_t *scratch, std::string &ident);
  int remove(const std::vector<std::string> &idents);

  PhoneEntry *phone(const std::string &kid);
  void addPhone(const std::string &kid, const std::string &keyHex, const std::string &name);
  void removePhone(const std::string &kid);

  void reset();

 private:
  Env &env_;
  std::string stateDir_, photosDir_, statePath_;
  void parse(const std::string &text);
};

bool readFile(const std::string &path, std::string &out);
