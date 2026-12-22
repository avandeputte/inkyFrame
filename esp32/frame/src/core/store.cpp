#include "store.h"

#include <ctype.h>
#include <errno.h>

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <set>

#include "ArduinoJson.h"
#include "crypto.h"
#include "photo.h"

bool readFile(const std::string &path, std::string &out) {
  FILE *f = fopen(path.c_str(), "rb");
  if (!f) return false;
  out.clear();
  char buf[1024];
  size_t got;
  while ((got = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, got);
  fclose(f);
  return true;
}

// Photo files go to and from the card in small pieces through a buffer in the chip's own RAM: whole-file
// transfers straight between the card and PSRAM failed on the rev E board, small ones did not.
static uint8_t bounce[4096];

static size_t readAll(FILE *f, uint8_t *out, size_t n) {
  size_t done = 0;
  while (done < n) {
    size_t step = n - done > sizeof(bounce) ? sizeof(bounce) : n - done;
    size_t got = fread(bounce, 1, step, f);
    memcpy(out + done, bounce, got);
    done += got;
    if (got != step) break;
  }
  return done;
}

static bool writeAll(const std::string &path, const uint8_t *data, size_t n) {
  FILE *f = fopen(path.c_str(), "wb");
  if (!f) return false;
  size_t done = 0;
  while (done < n) {
    size_t step = n - done > sizeof(bounce) ? sizeof(bounce) : n - done;
    memcpy(bounce, data + done, step);
    size_t wrote = fwrite(bounce, 1, step, f);
    if (wrote != step) break;
    done += wrote;
  }
  bool ok = done == n && fflush(f) == 0;
  ok = fsync(fileno(f)) == 0 && ok;
  ok = fclose(f) == 0 && ok;
  return ok;
}

// rename over an existing file (FAT will not, so the old one goes first)
static bool replaceFile(const std::string &from, const std::string &to) {
  if (rename(from.c_str(), to.c_str()) == 0) return true;
  ::remove(to.c_str());
  return rename(from.c_str(), to.c_str()) == 0;
}

static bool isOurName(const char *name, size_t suffixLen, const char *suffix) {
  size_t n = strlen(name);
  return n == 16 + suffixLen && !strcmp(name + 16, suffix);
}

Store::Store(Env &env, const std::string &stateDir, const std::string &photosDir)
    : env_(env), stateDir_(stateDir), photosDir_(photosDir), statePath_(stateDir + "/state.json") {}

void Store::parse(const std::string &text) {
  JsonDocument doc;
  if (deserializeJson(doc, text)) return;
  if (doc["id"].is<const char *>()) id = doc["id"].as<std::string>();
  JsonObject s = doc["settings"];
  if (s["name"].is<const char *>()) settings.name = s["name"].as<std::string>();
  if (s["interval"].is<int>()) settings.interval = s["interval"];
  if (s["order"].is<const char *>()) settings.order = s["order"].as<std::string>();
  if (s["quiet"].is<JsonObject>()) {
    settings.quiet = true;
    settings.quietFrom = s["quiet"]["from"];
    settings.quietTo = s["quiet"]["to"];
  }
  if (s["hang"].is<const char *>()) settings.hang = s["hang"].as<std::string>();
  if (s["paused"].is<bool>()) settings.paused = s["paused"];
  if (s["battery_text"].is<bool>()) settings.batteryText = s["battery_text"];
  for (JsonObject p : doc["phones"].as<JsonArray>())
    phones.push_back({p["kid"].as<std::string>(), p["key"].as<std::string>(), p["name"].as<std::string>(), p["t"].as<int64_t>()});
  for (JsonObject p : doc["photos"].as<JsonArray>())
    photos.push_back({p["id"].as<std::string>(), p["t"].as<int64_t>(), p["s"].as<uint32_t>()});
  if (doc["showing"].is<const char *>()) showing = doc["showing"].as<std::string>();
  changed = doc["changed"] | (int64_t)0;
  tz = doc["tz"] | 0;
  for (JsonVariant q : doc["queue"].as<JsonArray>()) queue.push_back(q.as<std::string>());
}

std::string Store::tag() const {
  std::string end = id.size() > 4 ? id.substr(id.size() - 4) : id;
  for (char &c : end) c = (char)toupper((unsigned char)c);
  return end;
}

std::string Store::ownName() const {
  std::string end = tag();
  return end.empty() ? "inkyFrame" : "inkyFrame " + end;
}

void Store::begin() {
  mkdir(photosDir_.c_str(), 0755);
  std::string text;
  if (readFile(statePath_, text)) parse(text);
  if (id.empty()) {
    uint8_t raw[6];
    env_.random(raw, sizeof(raw));
    id = crypto::hex(raw, sizeof(raw));
  }
  // a new frame, and one from before frames had names of their own
  if (settings.name == "inkyFrame") settings.name = ownName();
  // a line without a file, a file without a line, and pieces left by a power cut
  std::set<std::string> onDisk;
  std::vector<std::string> parts;
  DIR *dir = opendir(photosDir_.c_str());
  bool listedAll = false;
  if (dir) {
    errno = 0;
    while (struct dirent *e = readdir(dir)) {
      if (isOurName(e->d_name, 4, ".ifp")) onDisk.insert(std::string(e->d_name, 16));
      else if (strstr(e->d_name, ".part")) parts.push_back(e->d_name);
    }
    listedAll = errno == 0;
    closedir(dir);
  }
  if (!listedAll) {
    // a folder that cannot be read says nothing about which photos are there: forget none, delete none
    logLine(env_, "the photo folder could not be listed: keeping the list of %u photos as it is", (unsigned)photos.size());
    save();
    return;
  }
  for (auto &p : parts) ::remove((photosDir_ + "/" + p).c_str());
  std::vector<PhotoEntry> kept;
  std::set<std::string> listed;
  for (auto &p : photos)
    if (onDisk.count(p.id) && !listed.count(p.id)) {
      kept.push_back(p);
      listed.insert(p.id);
    }
  photos = kept;
  uint8_t *scratch = nullptr;
  for (auto &stray : onDisk) {
    if (listed.count(stray)) continue;
    size_t n = 0;
    uint8_t *data = read(stray, n);
    if (!scratch) scratch = env_.bigAlloc(photo::FRAME_BYTES);
    bool good = data && scratch && photo::id(data, n) == stray && photo::frame(data, n, scratch);
    if (data) env_.bigFree(data);
    if (good) {
      struct stat st;
      int64_t t = stat(path(stray).c_str(), &st) == 0 ? (int64_t)st.st_mtime : env_.now();
      photos.push_back({stray, t, (uint32_t)n});
    } else if (data && scratch) {   // read whole and not a photo; one that could not be read is left alone
      ::remove(path(stray).c_str());
    }
  }
  if (scratch) env_.bigFree(scratch);
  save();
}

bool Store::save() {
  JsonDocument doc;
  doc["id"] = id;
  JsonObject s = doc["settings"].to<JsonObject>();
  s["name"] = settings.name;
  s["interval"] = settings.interval;
  s["order"] = settings.order;
  if (settings.quiet) {
    s["quiet"]["from"] = settings.quietFrom;
    s["quiet"]["to"] = settings.quietTo;
  } else {
    s["quiet"] = nullptr;
  }
  s["hang"] = settings.hang;
  s["paused"] = settings.paused;
  s["battery_text"] = settings.batteryText;
  JsonArray ph = doc["phones"].to<JsonArray>();
  for (auto &p : phones) {
    JsonObject o = ph.add<JsonObject>();
    o["kid"] = p.kid;
    o["key"] = p.key;
    o["name"] = p.name;
    o["t"] = p.t;
  }
  JsonArray pa = doc["photos"].to<JsonArray>();
  for (auto &p : photos) {
    JsonObject o = pa.add<JsonObject>();
    o["id"] = p.id;
    o["t"] = p.t;
    o["s"] = p.s;
  }
  if (showing.empty()) doc["showing"] = nullptr;
  else doc["showing"] = showing;
  doc["changed"] = changed;
  doc["tz"] = tz;
  JsonArray q = doc["queue"].to<JsonArray>();
  for (auto &i : queue) q.add(i);
  std::string text;
  serializeJson(doc, text);
  std::string temp = statePath_ + ".new";
  if (!writeAll(temp, (const uint8_t *)text.data(), text.size()) || !replaceFile(temp, statePath_)) {
    env_.log("could not save state.json");
    return false;
  }
  return true;
}

static bool isInt(JsonVariantConst v) { return v.is<long long>() && !v.is<bool>(); }

static bool validQuiet(JsonVariantConst v) {
  if (!v.is<JsonObjectConst>()) return false;
  JsonVariantConst from = v["from"], to = v["to"];
  if (!isInt(from) || !isInt(to)) return false;
  long long f = from.as<long long>(), t = to.as<long long>();
  return f >= 0 && f < 1440 && t >= 0 && t < 1440 && f != t;
}

static std::string trimmed(const std::string &s) {
  const char *ws = " \t\r\n\f\v";
  size_t a = s.find_first_not_of(ws);
  if (a == std::string::npos) return "";
  size_t b = s.find_last_not_of(ws);
  return s.substr(a, b - a + 1);
}

// the first `count` characters of UTF-8 text, as Python's text[:count] counts them
static std::string firstChars(const std::string &s, size_t count) {
  size_t i = 0, chars = 0;
  while (i < s.size() && chars < count) {
    unsigned char c = s[i];
    i += c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
    chars++;
  }
  return s.substr(0, i > s.size() ? s.size() : i);
}

bool Store::set(JsonObjectConst changes, std::string &wrong) {
  Settings next = settings;
  bool orderChanged = false;
  for (JsonPairConst kv : changes) {
    std::string key = kv.key().c_str();
    JsonVariantConst v = kv.value();
    if (key == "name" && v.is<const char *>() && !trimmed(v.as<std::string>()).empty()) {
      next.name = firstChars(trimmed(v.as<std::string>()), 40);
    } else if (key == "interval" && isInt(v) && v.as<long long>() >= 5 && v.as<long long>() <= 10080) {
      next.interval = v.as<int>();
    } else if (key == "order" && v.is<const char *>() && (v.as<std::string>() == "sequence" || v.as<std::string>() == "shuffle")) {
      next.order = v.as<std::string>();
      orderChanged = true;
    } else if (key == "hang" && v.is<const char *>() && (v.as<std::string>() == "landscape" || v.as<std::string>() == "portrait")) {
      next.hang = v.as<std::string>();
    } else if (key == "paused" && v.is<bool>()) {
      next.paused = v.as<bool>();
    } else if (key == "battery_text" && v.is<bool>()) {
      next.batteryText = v.as<bool>();
    } else if (key == "quiet" && v.isNull()) {
      next.quiet = false;
    } else if (key == "quiet" && validQuiet(v)) {
      next.quiet = true;
      next.quietFrom = v["from"].as<int>();
      next.quietTo = v["to"].as<int>();
    } else {
      wrong = key;
      return false;
    }
  }
  settings = next;
  if (orderChanged) queue.clear();
  save();
  return true;
}

std::string Store::path(const std::string &ident) const { return photosDir_ + "/" + ident + ".ifp"; }

int Store::index(const std::string &ident) const {
  for (size_t i = 0; i < photos.size(); i++)
    if (photos[i].id == ident) return (int)i;
  return -1;
}

bool Store::has(const std::string &ident) const { return index(ident) >= 0; }

uint64_t Store::free() const { return env_.freeBytes(); }

// The card on the rev E board now and then fails the first command after it has been left alone for a
// while; the driver then starts the card afresh on the next call, which works. So card work is tried a
// few times before it counts as failed.
static const int TRIES = 4;
static void breathe() { usleep(50000); }

uint8_t *Store::read(const std::string &ident, size_t &n) const {
  n = 0;
  for (int attempt = 0; attempt < TRIES; attempt++) {
    if (attempt) breathe();
    FILE *f = fopen(path(ident).c_str(), "rb");
    if (!f) continue;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *data = size > 0 && (size_t)size <= photo::FILE_MAX ? env_.bigAlloc(size) : nullptr;
    bool whole = data && readAll(f, data, size) == (size_t)size;
    fclose(f);
    if (whole) {
      n = size;
      return data;
    }
    if (data) env_.bigFree(data);
  }
  return nullptr;
}

long Store::part(const std::string &ident, size_t start, size_t length, std::vector<uint8_t> &out) const {
  for (int attempt = 0; attempt < TRIES; attempt++) {
    if (attempt) breathe();
    FILE *f = fopen(path(ident).c_str(), "rb");
    if (!f) continue;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    out.clear();
    bool whole = true;
    if (size >= 0 && (long)start < size) {
      fseek(f, start, SEEK_SET);
      size_t want = (size_t)size - start < length ? (size_t)size - start : length;
      out.resize(want);
      whole = readAll(f, out.data(), want) == want;
    }
    fclose(f);
    if (size >= 0 && whole) return size;
  }
  out.clear();
  return -1;
}

Store::AddResult Store::add(const uint8_t *data, size_t n, uint8_t *scratch, std::string &ident) {
  ident = photo::id(data, n);
  if (has(ident)) return HAD;
  if (n > photo::FILE_MAX || !photo::frame(data, n, scratch)) return BAD_PHOTO;
  if (n > free()) return FULL;
  std::string temp = path(ident) + ".part";
  bool kept = false;
  for (int attempt = 0; attempt < TRIES && !kept; attempt++) {
    if (attempt) breathe();
    if (!writeAll(temp, data, n)) continue;
    // read it back before it counts: a card that garbles a write must not leave a photo that cannot be shown
    std::string tempId;
    FILE *f = fopen(temp.c_str(), "rb");
    uint8_t *back = f ? env_.bigAlloc(n) : nullptr;
    if (back) {
      if (readAll(f, back, n) == n) tempId = photo::id(back, n);
      env_.bigFree(back);
    }
    if (f) fclose(f);
    kept = tempId == ident && replaceFile(temp, path(ident));
    if (!kept) logLine(env_, "photo %s did not read back right after writing it (try %d)", ident.c_str(), attempt + 1);
  }
  if (!kept) {
    ::remove(temp.c_str());
    return FAILED;
  }
  photos.push_back({ident, env_.now(), (uint32_t)n});
  if (settings.order == "shuffle") {
    uint32_t r;
    env_.random((uint8_t *)&r, sizeof(r));
    queue.insert(queue.begin() + r % (queue.size() + 1), ident);
  }
  save();
  return ADDED;
}

int Store::remove(const std::vector<std::string> &idents) {
  std::set<std::string> gone;
  for (auto &i : idents)
    if (has(i)) gone.insert(i);
  std::vector<PhotoEntry> left;
  for (auto &p : photos)
    if (!gone.count(p.id)) left.push_back(p);
  photos = left;
  std::vector<std::string> q;
  for (auto &i : queue)
    if (!gone.count(i)) q.push_back(i);
  queue = q;
  save();
  for (auto &i : gone) ::remove(path(i).c_str());
  return (int)gone.size();
}

PhoneEntry *Store::phone(const std::string &kid) {
  for (auto &p : phones)
    if (p.kid == kid) return &p;
  return nullptr;
}

void Store::addPhone(const std::string &kid, const std::string &keyHex, const std::string &name) {
  phones.push_back({kid, keyHex, firstChars(name, 40), env_.now()});
  if (phones.size() > PHONES_MAX) phones.erase(phones.begin(), phones.begin() + (phones.size() - PHONES_MAX));
  save();
}

void Store::removePhone(const std::string &kid) {
  std::vector<PhoneEntry> left;
  for (auto &p : phones)
    if (p.kid != kid) left.push_back(p);
  phones = left;
  save();
}

void Store::reset() {
  std::string hang = settings.hang;
  phones.clear();
  photos.clear();
  queue.clear();
  showing.clear();
  changed = 0;
  settings = Settings();
  settings.name = ownName();
  settings.hang = hang;
  save();
  std::vector<std::string> names;
  DIR *dir = opendir(photosDir_.c_str());
  if (dir) {
    while (struct dirent *e = readdir(dir))
      if (e->d_name[0] != '.') names.push_back(e->d_name);
    closedir(dir);
  }
  for (auto &n : names) ::remove((photosDir_ + "/" + n).c_str());
}
