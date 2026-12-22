// The frame's logic on a computer, driven line by line from test_frame.py:
//   R hex  bytes written to RX            D hex  bytes written to DATA
//   P      button A held two seconds      W      button A held ten seconds
//   H ms:0|1 ... until   one button's line going down (1) and up (0) at those times, looked at every
//                        100 ms until `until`: answers "A what ms" for each thing the hold asks for
//                        ("back:300" first: the button went down 300 ms before the clock started)
//   K hex  a photo file from the hotspot  T s    the clock (epoch seconds)   M ms  milliseconds since start
//   J      the panel is free: what does it draw (it is then drawn)        N     next change
//   G json store.set                      C s    store.changed              Z m   store.tz
//   L      store state as JSON            X      restart from what is on disk
//   S      sleep and wake: restart, the panel still showing what it did
// Each command answers with zero or more lines and then a line ".". Fragments for TX come as "F hex".
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "../src/core/buttons.h"
#include "../src/core/crypto.h"
#include "../src/core/notice.h"
#include "../src/core/overlay.h"
#include "../src/core/photo.h"
#include "../src/core/rotator.h"
#include "../src/core/service.h"
#include "../src/core/store.h"

struct HostEnv : Env {
  int64_t clock = 1800000000;
  uint32_t ms = 1000;
  int64_t now() override { return clock; }
  uint32_t millis() override { return ms; }
  void random(uint8_t *out, size_t n) override {
    FILE *f = fopen("/dev/urandom", "rb");
    fread(out, 1, n, f);
    fclose(f);
  }
  uint64_t freeBytes() override { return 50ull * 1024 * 1024; }
  void setClock(int64_t s) override {
    clock = s;
    printf("CLOCK %lld\n", (long long)s);
  }
  void send(const uint8_t *fragment, size_t n) override { printf("F %s\n", crypto::hex(fragment, n).c_str()); }
  uint8_t *bigAlloc(size_t n) override { return (uint8_t *)malloc(n); }
  void bigFree(void *p) override { free(p); }
  std::string hotspot = "off";
  bool hotspotStart(HotspotDetails &d) override {
    d.ssid = "inkyFrame-test";
    d.url = "http://192.168.4.1";
    d.token = "00112233445566778899aabbccddeeff";
    d.idle = 180;
    hotspot = "on";
    return true;
  }
  void hotspotStop() override { hotspot = "off"; }
  const char *hotspotState() override { return hotspot.c_str(); }
  void log(const char *line) override { fprintf(stderr, "log: %s\n", line); }
};

static std::string unhexAll(const std::string &h) {
  std::string out(h.size() / 2, '\0');
  crypto::unhex(h, (uint8_t *)&out[0], out.size());
  return out;
}

int main(int argc, char **argv) {
  std::string root = argv[1];
  HostEnv env;
  std::unique_ptr<Store> store;
  std::unique_ptr<Rotator> rotator;
  std::unique_ptr<Service> service;
  auto start = [&]() {
    service.reset();
    rotator.reset();
    store.reset(new Store(env, root, root + "/photos"));
    store->begin();
    rotator.reset(new Rotator(*store, env));
    service.reset(new Service(*store, *rotator, env, "esp32"));
    service->begin();
  };
  start();
  std::string line;
  setvbuf(stdout, nullptr, _IOFBF, 1 << 20);
  while (std::getline(std::cin, line)) {
    char c = line.empty() ? '?' : line[0];
    std::string arg = line.size() > 2 ? line.substr(2) : "";
    if (c == 'R' || c == 'D') {
      std::string bytes = unhexAll(arg);
      if (c == 'R') service->onRx((const uint8_t *)bytes.data(), bytes.size());
      else service->onData((const uint8_t *)bytes.data(), bytes.size());
    } else if (c == 'H') {
      Hold hold;
      std::vector<std::pair<uint32_t, bool>> edges;
      uint32_t until = 0;
      size_t at = 0;
      while (at < arg.size()) {
        size_t end = arg.find(' ', at);
        if (end == std::string::npos) end = arg.size();
        std::string word = arg.substr(at, end - at);
        size_t colon = word.find(':');
        if (word.compare(0, 5, "back:") == 0) hold.edge(true, 0u - (uint32_t)atoll(word.c_str() + 5));   // down before the clock started
        else if (colon == std::string::npos) until = (uint32_t)atoll(word.c_str());
        else edges.push_back({(uint32_t)atoll(word.c_str()), word[colon + 1] == '1'});
        at = end + 1;
      }
      size_t next = 0;
      for (uint32_t now = 0; now <= until; now += 100) {
        for (; next < edges.size() && edges[next].first <= now; next++) hold.edge(edges[next].second, edges[next].first);
        Hold::Asked what = hold.tick(now);
        if (what != Hold::NOTHING) printf("A %s %u\n", what == Hold::PRESS ? "press" : what == Hold::PAIR ? "pair" : "reset", (unsigned)now);
      }
      if (hold.watching()) printf("A watching\n");
    } else if (c == 'P') {
      service->openPairing();
    } else if (c == 'W') {
      service->reset();
    } else if (c == 'K') {
      std::string bytes = unhexAll(arg);
      std::string ident;
      bool had = false;
      const char *err = service->keep((const uint8_t *)bytes.data(), bytes.size(), ident, had);
      if (err) printf("K err %s\n", err);
      else printf("K ok %s %d\n", ident.c_str(), had ? 1 : 0);
    } else if (c == 'T') {
      env.clock = atoll(arg.c_str());
    } else if (c == 'M') {
      env.ms = strtoul(arg.c_str(), nullptr, 10);
    } else if (c == 'J') {
      Job job = rotator->decide();
      if (job.kind == Job::PHOTO) {
        size_t n = 0;
        uint8_t *data = store->read(job.id, n);
        uint8_t *raw = (uint8_t *)malloc(photo::FRAME_BYTES);
        bool ok = data && photo::frame(data, n, raw);
        uint8_t digest[32];
        crypto::sha256(raw, photo::FRAME_BYTES, digest);
        printf("J PHOTO %s %s\n", job.id.c_str(), ok ? crypto::hex(digest, 32).c_str() : "bad");
        free(raw);
        free(data);
        rotator->drawn(job, ok);
      } else if (job.kind == Job::NOTICE) {
        printf("J NOTICE %s %s\n", job.paired ? "photos" : "pair", job.portrait ? "portrait" : "landscape");
        rotator->drawn(job, true);
      } else {
        printf("J NONE\n");
      }
    } else if (c == 'S') {   // sleep and wake: all is built again from disk, and the panel still shows what it did
      std::string panel = rotator->onPanel();
      start();
      rotator->assumeOnPanel(panel);
    } else if (c == 'N') {
      printf("N %lld\n", (long long)rotator->nextChange());
    } else if (c == 'G') {
      std::string wrong;
      JsonDocument doc;
      deserializeJson(doc, arg);
      printf("G %s\n", store->set(doc.as<JsonObjectConst>(), wrong) ? "ok" : ("bad " + wrong).c_str());
    } else if (c == 'C') {
      store->changed = atoll(arg.c_str());
    } else if (c == 'Z') {
      store->tz = atoi(arg.c_str());
    } else if (c == 'L') {
      store->save();
      std::string text;
      readFile(root + "/state.json", text);
      printf("L %s\n", text.c_str());
    } else if (c == 'X') {
      start();
    } else if (c == 'O') {
      // the low battery mark on a white frame, hung landscape (0) or portrait (1): the frame as hex
      uint8_t *raw = (uint8_t *)malloc(photo::FRAME_BYTES);
      memset(raw, 0x11, photo::FRAME_BYTES);
      overlay::lowBattery(raw, arg == "1");
      printf("O %s\n", crypto::hex(raw, photo::FRAME_BYTES).c_str());
      free(raw);
    } else if (c == 'B') {
      // the battery level in small print on a white frame: "B <portrait 0/1> <percent> <beside 0/1>"
      int portrait = 0, percent = 0, beside = 0;
      sscanf(arg.c_str(), "%d %d %d", &portrait, &percent, &beside);
      uint8_t *raw = (uint8_t *)malloc(photo::FRAME_BYTES);
      memset(raw, 0x11, photo::FRAME_BYTES);
      if (beside) overlay::lowBattery(raw, portrait);
      overlay::batteryText(raw, portrait, percent, beside);
      printf("B %s\n", crypto::hex(raw, photo::FRAME_BYTES).c_str());
      free(raw);
    } else if (c == 'Y') {
      rotator->redraw();
    } else if (c == 'Q' || c == 'U') {
      // the SHA-256 of a notice screen: Q the pairing screen of the frame with this tag (none: this frame's own),
      // U "no photos yet", upright with 1 and lying with 0
      uint8_t *raw = (uint8_t *)malloc(photo::FRAME_BYTES);
      bool ok = c == 'Q' ? notice::pair(raw, arg.empty() ? store->tag() : arg) : notice::photos(raw, arg == "1");
      uint8_t digest[32];
      crypto::sha256(raw, photo::FRAME_BYTES, digest);
      printf("%c %s\n", c, ok ? crypto::hex(digest, 32).c_str() : "bad");
      free(raw);
    } else if (c == 'I') {
      // inflate a raw deflate stream (hex) and print the SHA-256 of the result, or "bad"
      std::string bytes = unhexAll(arg);
      uint8_t *raw = (uint8_t *)malloc(photo::FRAME_BYTES);
      bool ok = photo::inflateFrame((const uint8_t *)bytes.data(), bytes.size(), raw, true);
      uint8_t digest[32];
      crypto::sha256(raw, photo::FRAME_BYTES, digest);
      printf("I %s\n", ok ? crypto::hex(digest, 32).c_str() : "bad");
      free(raw);
    }
    printf(".\n");
    fflush(stdout);
  }
  return 0;
}
