// What the frame's logic needs from the board it runs on. main.cpp gives the real one, test/host a fake.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string>

struct HotspotDetails {
  std::string ssid, psk, url, token;
  int idle = 0;
};

struct Env {
  virtual ~Env() {}
  virtual int64_t now() = 0;                                  // epoch seconds (wrong until a phone sets the clock)
  virtual uint32_t millis() = 0;                              // since start
  virtual void random(uint8_t *out, size_t n) = 0;            // from the hardware generator
  virtual uint64_t freeBytes() = 0;                           // room left for photos, a reserve already taken off
  virtual void setClock(int64_t seconds) {}
  virtual void send(const uint8_t *fragment, size_t n) = 0;   // one notification on TX
  virtual uint8_t *bigAlloc(size_t n) = 0;                    // PSRAM on the board
  virtual void bigFree(void *p) = 0;
  virtual int battery() { return -1; }                        // percent, or -1 when unknown
  // the frame's own Wi-Fi network for photos; fills in the details, which start() makes up
  virtual bool hotspotStart(HotspotDetails &details) { return false; }
  virtual void hotspotStop() {}
  virtual const char *hotspotState() { return "off"; }
  virtual void log(const char *line) {}
};

void logLine(Env &env, const char *fmt, ...);
