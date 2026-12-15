#include "service.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "ArduinoJson.h"
#include "crypto.h"
#include "photo.h"

static const uint8_t FIRST = 0x01, LAST = 0x02, ENCRYPTED = 0x04;
static const size_t MESSAGE_MAX = 16384;
static const uint32_t PAIRING_MS = 120000;
static const size_t LIST_PAGE = 50;
static const size_t GET_PIECE = 12000;

void logLine(Env &env, const char *fmt, ...) {
  char line[200];
  va_list args;
  va_start(args, fmt);
  vsnprintf(line, sizeof(line), fmt, args);
  va_end(args);
  env.log(line);
}

void Service::begin() { newSession(); }

void Service::newSession() {
  uint8_t raw[8];
  env_.random(raw, sizeof(raw));
  session_ = crypto::hex(raw, sizeof(raw));
  lastN_.clear();
}

void Service::dropUpload() {
  if (upload_.data) env_.bigFree(upload_.data);
  upload_ = Upload();
}

void Service::openPairing() {
  pairingUntil_ = env_.millis() + PAIRING_MS;
  pairingOpen_ = true;
  logLine(env_, "pairing open for %u seconds", (unsigned)(PAIRING_MS / 1000));
}

bool Service::pairingOpen() {
  if (pairingOpen_ && (int32_t)(env_.millis() - pairingUntil_) >= 0) pairingOpen_ = false;
  return pairingOpen_;
}

void Service::reset() {
  pairingOpen_ = false;
  newSession();
  dropUpload();
  env_.hotspotStop();
  store_.reset();
  rotator_.poke();
}

void Service::disconnected() {
  incoming_.clear();
  joining_ = false;
  dropUpload();
}

void Service::onRx(const uint8_t *data, size_t n) {
  if (!n) return;
  uint8_t flags = data[0];
  if (flags & FIRST) {
    incoming_.clear();
    joining_ = true;
    incomingEncrypted_ = flags & ENCRYPTED;
  }
  if (!joining_) return;
  incoming_.insert(incoming_.end(), data + 1, data + n);
  if (incoming_.size() > MESSAGE_MAX) {
    incoming_.clear();
    joining_ = false;
    return;
  }
  if (flags & LAST) {
    std::vector<uint8_t> body;
    body.swap(incoming_);
    joining_ = false;
    message(body.data(), body.size(), incomingEncrypted_);
  }
}

void Service::onData(const uint8_t *data, size_t n) {
  Upload &u = upload_;
  if (!u.data || n < 4) return;
  uint32_t offset = data[0] | (data[1] << 8) | ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
  if (offset != u.got || offset + (n - 4) > u.size) {
    u.broken = true;
    return;
  }
  memcpy(u.data + u.got, data + 4, n - 4);
  u.got += n - 4;
}

// ---------------------------------------------------------------- replies

static std::string errorReply(JsonVariantConst ident, const char *code) {
  JsonDocument doc;
  doc["i"] = ident;
  doc["ok"] = false;
  doc["e"] = code;
  std::string out;
  serializeJson(doc, out);
  return out;
}

void Service::reply(const std::string &json, const uint8_t *key, const std::string &kid, const std::vector<uint8_t> *blob) {
  std::vector<uint8_t> body(json.begin(), json.end());
  if (blob) {
    body.push_back(0);
    body.insert(body.end(), blob->begin(), blob->end());
  }
  uint8_t flags = 0;
  if (key) {
    std::vector<uint8_t> sealed(4 + 12 + body.size() + 16);
    crypto::unhex(kid, sealed.data(), 4);
    env_.random(sealed.data() + 4, 12);
    crypto::seal(key, sealed.data() + 4, 'R', body.data(), body.size(), sealed.data() + 16);
    body.swap(sealed);
    flags = ENCRYPTED;
  }
  size_t room = mtu_ > 1 ? mtu_ - 1 : 1;
  std::vector<uint8_t> fragment;
  for (size_t start = 0; start < body.size(); start += room) {
    size_t len = body.size() - start < room ? body.size() - start : room;
    fragment.assign(1, flags | (start == 0 ? FIRST : 0) | (start + room >= body.size() ? LAST : 0));
    fragment.insert(fragment.end(), body.begin() + start, body.begin() + start + len);
    env_.send(fragment.data(), fragment.size());
  }
}

// ---------------------------------------------------------------- one message

static bool isInt(JsonVariantConst v) { return v.is<long long>() && !v.is<bool>(); }

static void settingsJson(const Settings &s, JsonObject o) {
  o["name"] = s.name;
  o["interval"] = s.interval;
  o["order"] = s.order;
  if (s.quiet) {
    o["quiet"]["from"] = s.quietFrom;
    o["quiet"]["to"] = s.quietTo;
  } else {
    o["quiet"] = nullptr;
  }
  o["hang"] = s.hang;
  o["paused"] = s.paused;
  o["battery_text"] = s.batteryText;
}

// Each handler fills r (and maybe blob) and returns nullptr, or returns an error code.
struct Handlers {
  Service &s;
  JsonObjectConst a;
  JsonObject r;
  std::vector<uint8_t> &blob;
  bool &hasBlob;
  const std::string &kid;

  const char *status() {
    r["name"] = s.store_.settings.name;
    r["photos"] = s.store_.photos.size();
    r["free"] = s.store_.free();
    if (s.store_.showing.empty()) r["showing"] = nullptr;
    else r["showing"] = s.store_.showing;
    r["paused"] = s.store_.settings.paused;
    int64_t due = s.rotator_.nextChange();
    if (due < 0) r["next"] = nullptr;
    else r["next"] = due;
    r["clock"] = s.clockSet;
    r["hotspot"] = s.env_.hotspotState();
    int battery = s.env_.battery();
    if (battery < 0) r["battery"] = nullptr;
    else r["battery"] = battery;
    r["max"] = photo::FILE_MAX;
    return nullptr;
  }

  const char *time() {
    JsonVariantConst t = a["t"], tz = a["tz"];
    if (!(t.is<double>() || isInt(t)) || t.is<bool>()) return "bad_request";
    long long zone = 0;
    if (!tz.isUnbound()) {
      if (!isInt(tz)) return "bad_request";
      zone = tz.as<long long>();
    }
    if (zone > 14 * 60 || zone < -14 * 60) return "bad_request";
    double seconds = t.as<double>();
    double off = (double)s.env_.now() - seconds;
    if (off > 2 || off < -2) {
      // The time since the last change stays what it was. A frame that lost its clock (a power cut, new
      // firmware) would otherwise take the correction for an hour that passed, and change the photo.
      int64_t was = s.env_.now();
      s.env_.setClock((int64_t)seconds);
      if (s.store_.changed > 0) s.store_.changed += (int64_t)seconds - was;
    }
    s.clockSet = true;
    s.store_.tz = (int)zone;
    s.store_.save();
    s.rotator_.poke();
    return nullptr;
  }

  const char *settings() {
    settingsJson(s.store_.settings, r);
    return nullptr;
  }

  const char *set() {
    std::string wrong;
    if (!s.store_.set(a, wrong)) return "bad_request";
    s.rotator_.poke();
    settingsJson(s.store_.settings, r);
    return nullptr;
  }

  const char *list() {
    long long from = 0;
    if (!a["from"].isUnbound()) {
      if (!isInt(a["from"])) return "bad_request";
      from = a["from"].as<long long>();
    }
    if (from < 0) from = 0;
    auto &photos = s.store_.photos;
    JsonArray out = r["photos"].to<JsonArray>();
    for (size_t i = from; i < photos.size() && i < (size_t)from + LIST_PAGE; i++) {
      JsonObject o = out.add<JsonObject>();
      o["id"] = photos[i].id;
      o["t"] = photos[i].t;
      o["s"] = photos[i].s;
    }
    r["total"] = photos.size();
    r["more"] = (size_t)from + LIST_PAGE < photos.size();
    return nullptr;
  }

  const char *thumb() {
    if (!a["id"].is<const char *>()) return "bad_request";
    std::string ident = a["id"].as<std::string>();
    if (!s.store_.has(ident)) return "not_found";
    std::vector<uint8_t> head;
    if (s.store_.part(ident, 0, 16, head) < 16) return "failed";
    photo::Parts parts;
    uint32_t thumbLen = head[8] | (head[9] << 8) | ((uint32_t)head[10] << 16) | ((uint32_t)head[11] << 24);
    if (thumbLen > photo::THUMB_MAX) return "failed";
    s.store_.part(ident, 16, thumbLen, blob);
    if (blob.size() != thumbLen) return "failed";
    hasBlob = true;
    return nullptr;
  }

  const char *get() {
    if (!a["id"].is<const char *>()) return "bad_request";
    long long at = 0;
    if (!a["at"].isUnbound()) {
      if (!isInt(a["at"])) return "bad_request";
      at = a["at"].as<long long>();
    }
    if (at < 0) return "bad_request";
    std::string ident = a["id"].as<std::string>();
    if (!s.store_.has(ident)) return "not_found";
    long size = s.store_.part(ident, at, GET_PIECE, blob);
    if (size < 0) return "failed";
    if (blob.empty()) return "bad_request";
    r["size"] = size;
    hasBlob = true;
    return nullptr;
  }

  const char *remove() {
    if (!a["ids"].is<JsonArrayConst>()) return "bad_request";
    std::vector<std::string> ids;
    for (JsonVariantConst v : a["ids"].as<JsonArrayConst>())
      if (v.is<const char *>()) ids.push_back(v.as<std::string>());
    r["deleted"] = s.store_.remove(ids);
    s.rotator_.poke();
    return nullptr;
  }

  const char *show() {
    if (!a["id"].is<const char *>()) return "bad_request";
    std::string ident = a["id"].as<std::string>();
    if (!s.store_.has(ident)) return "not_found";
    s.rotator_.show(ident);
    r["showing"] = ident;
    return nullptr;
  }

  const char *step(int by) {
    s.rotator_.step(by);
    if (s.store_.showing.empty()) r["showing"] = nullptr;
    else r["showing"] = s.store_.showing;
    return nullptr;
  }

  const char *putBegin() {
    if (!isInt(a["size"]) || !a["sha"].is<const char *>()) return "bad_request";
    long long size = a["size"].as<long long>();
    std::string sha = a["sha"].as<std::string>();
    if (sha.size() != 64) return "bad_request";
    if (size < 16 || size > (long long)photo::FILE_MAX) return "bad_size";
    std::string ident = sha.substr(0, 16);
    s.dropUpload();
    if (s.store_.has(ident)) {
      r["have"] = true;
      r["id"] = ident;
      return nullptr;
    }
    if ((uint64_t)size > s.store_.free()) return "full";
    s.upload_.data = s.env_.bigAlloc(size);
    if (!s.upload_.data) return "busy";
    s.upload_.size = size;
    s.upload_.sha = sha;
    r["have"] = false;
    r["id"] = ident;
    return nullptr;
  }

  const char *putEnd() {
    if (!s.upload_.data) return "bad_request";
    Service::Upload u = s.upload_;
    s.upload_ = Service::Upload();   // ours now: freed below
    const char *err = nullptr;
    if (u.broken || u.got != u.size) {
      err = "bad_size";
    } else {
      uint8_t digest[32];
      crypto::sha256(u.data, u.size, digest);
      if (crypto::hex(digest, 32) != u.sha) err = "bad_hash";
    }
    if (!err) {
      std::string ident;
      bool had = false;
      err = s.keep(u.data, u.size, ident, had);
      if (!err) {
        r["id"] = ident;
        r["photos"] = s.store_.photos.size();
        r["have"] = had;
      }
    }
    s.env_.bigFree(u.data);
    return err;
  }

  const char *hotspotOn() {
    HotspotDetails d;
    if (!s.env_.hotspotStart(d)) return "failed";
    r["ssid"] = d.ssid;
    r["psk"] = d.psk;
    r["url"] = d.url;
    r["token"] = d.token;
    r["idle"] = d.idle;
    return nullptr;
  }

  const char *hotspotOff() {
    s.env_.hotspotStop();
    return nullptr;
  }

  const char *unpair() {
    s.store_.removePhone(kid);
    s.rotator_.poke();
    return nullptr;
  }

  const char *run(const std::string &c) {
    if (c == "status") return status();
    if (c == "time") return time();
    if (c == "settings") return settings();
    if (c == "set") return set();
    if (c == "list") return list();
    if (c == "thumb") return thumb();
    if (c == "get") return get();
    if (c == "delete") return remove();
    if (c == "show") return show();
    if (c == "next") return step(+1);
    if (c == "prev") return step(-1);
    if (c == "put_begin") return putBegin();
    if (c == "put_end") return putEnd();
    if (c == "hotspot_on") return hotspotOn();
    if (c == "hotspot_off") return hotspotOff();
    if (c == "unpair") return unpair();
    return "bad_request";
  }
};

const char *Service::keep(const uint8_t *data, size_t n, std::string &ident, bool &had) {
  if (!scratch_) scratch_ = env_.bigAlloc(photo::FRAME_BYTES);
  if (!scratch_) return "busy";
  Store::AddResult result = store_.add(data, n, scratch_, ident);
  had = result == Store::HAD;
  switch (result) {
    case Store::ADDED:
    case Store::HAD:
      rotator_.poke();
      return nullptr;
    case Store::BAD_PHOTO: return "bad_photo";
    case Store::FULL: return "full";
    default: return "failed";
  }
}

void Service::message(const uint8_t *body, size_t n, bool encrypted) {
  uint8_t key[32];
  std::string kid;
  std::vector<uint8_t> plain;
  JsonDocument none;   // a null "i"
  if (encrypted) {
    if (n < 4 + 12 + 16) return;
    kid = crypto::hex(body, 4);
    PhoneEntry *phone = store_.phone(kid);
    if (!phone || !crypto::unhex(phone->key, key, 32)) {
      reply(errorReply(none.as<JsonVariantConst>(), "unpaired"), nullptr, "", nullptr);
      return;
    }
    plain.resize(n - 16 - 16);
    if (!crypto::open(key, body + 4, 'Q', body + 16, n - 16, plain.data())) {
      reply(errorReply(none.as<JsonVariantConst>(), "unpaired"), nullptr, "", nullptr);
      return;
    }
    body = plain.data();
    n = plain.size();
  }
  const uint8_t *useKey = encrypted ? key : nullptr;
  JsonDocument request;
  // a message is JSON, or JSON, a zero byte and binary: requests never carry binary
  if (deserializeJson(request, (const char *)body, n) || !request.is<JsonObject>() || !request["c"].is<const char *>() ||
      !(request["a"].isNull() || request["a"].is<JsonObject>())) {
    reply(errorReply(none.as<JsonVariantConst>(), "bad_request"), useKey, kid, nullptr);
    return;
  }
  JsonVariantConst ident = request["i"];
  std::string command = request["c"].as<std::string>();
  JsonDocument emptyArgs;
  emptyArgs.to<JsonObject>();
  JsonObjectConst args = request["a"].is<JsonObject>() ? request["a"].as<JsonObjectConst>() : emptyArgs.as<JsonObjectConst>();

  JsonDocument answer;
  answer["i"] = ident;
  answer["ok"] = true;
  JsonObject r = answer["r"].to<JsonObject>();
  std::vector<uint8_t> blob;
  bool hasBlob = false;
  const char *err = nullptr;

  if (encrypted) {
    JsonVariantConst count = request["n"];
    auto last = lastN_.find(kid);
    if (!request["s"].is<const char *>() || request["s"].as<std::string>() != session_ || !isInt(count) ||
        count.as<long long>() <= (last == lastN_.end() ? 0 : last->second)) {
      err = "stale";
    } else {
      lastN_[kid] = count.as<long long>();
      Handlers h{*this, args, r, blob, hasBlob, kid};
      err = h.run(command);
    }
  } else if (command == "hello") {
    JsonVariantConst mtu = args["mtu"];
    long long m = 20;
    if (!mtu.isUnbound()) {
      if (mtu.is<double>() || isInt(mtu)) m = (long long)mtu.as<double>();
      else err = "bad_request";
    }
    if (!err) {
      mtu_ = m < 20 ? 20 : m > 512 ? 512 : (int)m;
      newSession();
      dropUpload();
      r["proto"] = 1;
      r["id"] = store_.id;
      r["name"] = store_.settings.name;
      r["hw"] = hw_;
      r["version"] = FRAME_VERSION;
      r["pairing"] = pairingOpen();
      r["s"] = session_;
    }
  } else if (command == "pair") {
    uint8_t theirs[32], ours[32], newKey[32], kidRaw[4];
    if (!pairingOpen()) {
      err = "pairing_closed";
    } else if (!args["pub"].is<const char *>() || !crypto::unbase64(args["pub"].as<std::string>(), theirs, 32)) {
      err = "bad_request";
    } else if (!crypto::pair(env_, theirs, store_.id, ours, newKey)) {
      err = "failed";
    } else {
      env_.random(kidRaw, 4);
      std::string newKid = crypto::hex(kidRaw, 4);
      std::string name = args["name"].is<const char *>() && args["name"].as<std::string>().size() ? args["name"].as<std::string>() : "iPhone";
      store_.addPhone(newKid, crypto::hex(newKey, 32), name);
      pairingOpen_ = false;
      logLine(env_, "paired with %s", name.c_str());
      rotator_.poke();
      r["pub"] = crypto::base64(ours, 32);
      r["kid"] = newKid;
    }
  } else {
    err = "unpaired";
  }

  if (err) logLine(env_, "%s: %s", command.c_str(), err);
  else if (command != "status") logLine(env_, "%s", command.c_str());
  std::string out;
  if (err) {
    out = errorReply(ident, err);
  } else {
    serializeJson(answer, out);
  }
  reply(out, useKey, kid, err ? nullptr : (hasBlob ? &blob : nullptr));
}
