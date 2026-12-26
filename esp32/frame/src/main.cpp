// inkyFrame on the Inky carrier boards: rev E (a Seeed XIAO ESP32-S3 Plus under an Inky Impression 13.3) and
// rev F (an ESP32-S3-WROOM-1U on the board itself, driving the bare 13.3" Spectra 6 panel on its 60-way cable).
// One program for both: it tells them apart when it starts (whichBoard, further down).
//
// The same frame as the Raspberry Pi version (pi/inkyframe) and the same protocol (docs/PROTOCOL.md), so the
// iPhone app works with either. The frame's logic is in src/core and is tested on a computer (test/). This
// file is the board: the panel, Bluetooth, the Wi-Fi hotspot with its HTTP server, the card, the button.
//
// It runs on a battery, so it sleeps: the radio is off until button A is pressed, and between photo changes
// the whole board is in deep sleep with the display rail off. The clock wakes it for the next change (it
// draws and sleeps again, radio off); button A wakes it sooner and turns Bluetooth on, for three minutes
// after the last press or the last word from a phone (ten with a phone connected). While the panel redraws
// and while the display rail is emptied it sleeps lightly (see dozing).
//
// Button A is the only button it has: a press wakes it (and, once it is awake, shows the next photo), held
// two seconds it opens pairing, held ten seconds it resets the frame. The other three buttons are not read
// and wake nothing. With a computer on the USB socket it stays awake, so that it can be flashed and read.
//
// Photos live on the microSD card when a FAT32 card is in the slot (folder inkyframe), otherwise in the
// board's own flash (room for a few dozen). Settings and paired phones are always in the board's flash.
//
// Over the USB port (115200) it logs what it does; send "s" for a status line, "p" to open pairing
// (as holding button A for two seconds), "b" for Bluetooth on (as a press of button A), "n" for the next photo,
// "z" to sleep now, "Z" to sleep for half a minute, "d" to doze during a redraw with a computer attached too,
// "r" to restart. On rev F, "m" swaps one byte of the panel's settings between Seeed's value and the Inky's
// until the next start (see drawPanel).
//
// On rev E it never switches the 5 V output on: that output feeds the XIAO's own USB socket.

#include <Arduino.h>
#include <BLE2902.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <LittleFS.h>
#include <SPI.h>
#include <WiFi.h>
#include <Wire.h>
#include <esp_http_server.h>
#include <sys/time.h>

#include "core/buttons.h"
#include "core/crypto.h"
#include "core/notice.h"
#include "core/overlay.h"
#include "core/photo.h"
#include "core/rotator.h"
#include "core/service.h"
#include "core/store.h"
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "ff.h"
#include "freertos/message_buffer.h"
extern "C" {
#include "diskio.h"
#include "diskio_impl.h"
}
#include "sd_diskio.h"

// ---------------------------------------------------------------- the two carriers and their pins
// The same on both: the panel's BUSY, the two I2C lines, the clock and the data lines that the panel and
// the card share, the display rail's switch, button A, the card's select. Buttons B, C and D are on pads
// 12, 1 and 2 on both. This program never touches those pads.
const int PIN_BUSY = 4, PIN_SDA = 5, PIN_SCL = 6, PIN_SCK = 7, PIN_MISO = 8, PIN_MOSI = 9;
const int PIN_EPD_PWR = 10, PIN_SW_A = 13, PIN_SD_CS = 41;
// Not the same: these hold rev E's numbers until whichBoard() has seen a rev F. -1: the board has no such line.
static int PIN_SD_DETECT = 3, PIN_CS0 = 44, PIN_CS1 = 11, PIN_DC = 38, PIN_RST = 39;
static int PIN_LED = 43;        // rev E: the Inky's LED, kept dark
static int PIN_XIAO_LED = 21;   // rev E: the XIAO's own LED, on when low
// Pad 42. On rev E, high puts 5 V on the XIAO's USB socket: it is never high there. On rev F, high powers the
// I2C pull-ups and the sensor socket. Low is right on both, so it is driven low before the board is known.
const int PIN_42 = 42;
static int PIN_I2C_PWR = -1;    // rev F's use of pad 42
// Rev F only
static int PIN_BS1 = -1;                 // 38: the panel's bus-mode line, pulled up to the display rail. Read, never driven.
static int PIN_SI2 = -1, PIN_SI3 = -1;   // 11, 14: the panel's third and fourth data line, which this program does not use
static int PIN_CHG_PG = -1;              // 3: low while a supply is connected (USB or the screw terminal)
static int PIN_CHG_STAT = -1;            // 39: low while the battery charges; blinks when the charger has stopped on a fault
static int PIN_CHG_CE = -1;              // 48: left alone, charging is allowed (the board holds it low); high stops it
static int PIN_QT_FAULT = -1;            // 47: low while the sensor socket draws more than its switch allows
const int PIN_BOARD_ID = 40, PIN_BOARD_ID2 = 48;

enum Carrier { REV_E, REV_F, NOT_KNOWN };
static Carrier carrier = REV_E;

extern "C" unsigned char ff_disk_initialize(unsigned char pdrv);
// the SD driver's own disk functions (not in its header)
DSTATUS ff_sd_initialize(uint8_t pdrv);
DSTATUS ff_sd_status(uint8_t pdrv);
DRESULT ff_sd_read(uint8_t pdrv, uint8_t *buffer, DWORD sector, UINT count);
DRESULT ff_sd_write(uint8_t pdrv, const uint8_t *buffer, DWORD sector, UINT count);
DRESULT ff_sd_ioctl(uint8_t pdrv, uint8_t cmd, void *buff);

static SemaphoreHandle_t lock;   // the store, the rotation and the protocol: one task at a time
struct Held {
  Held() { xSemaphoreTakeRecursive(lock, portMAX_DELAY); }
  ~Held() { xSemaphoreGiveRecursive(lock); }
};

static void say(const char *fmt, ...) {
  char line[420];
  va_list args;
  va_start(args, fmt);
  vsnprintf(line, sizeof(line), fmt, args);
  va_end(args);
  uint32_t ms = millis();
  Serial.printf("[%5lu.%03lu] %s\n", (unsigned long)(ms / 1000), (unsigned long)(ms % 1000), line);
}

// ---------------------------------------------------------------- which carrier this is
// Rev F ties pad 40 to ground through 2k. On rev E that pad is a spare test pad with nothing on it. It is
// read against the chip's own weak pull-up (some 45k), nine times, and the majority counts. High: rev E, and
// nothing else is asked, so a rev E board starts exactly as it did before there was a rev F. Low: rev F, but
// only with its second mark too: pad 48, the charger's enable line, which rev F holds low through 10k. Low
// without that mark is a board this program does not know, and it then drives none of the lines that
// differ between the boards (see notKnown).
//
// The answer is kept through a sleep: a frame that wakes from its own sleep is on the board it fell asleep
// on, so the pads are only asked after a power-up, a reset or a flash. (On rev F the second question puts
// about 0.6 V on the charger's enable line for a few milliseconds, which is between that chip's two
// thresholds, and by TI's data sheet a toggle of that line starts the charge's ten-hour limit over. A frame
// that wakes several times a day must not be able to do that by accident.)
RTC_DATA_ATTR static uint8_t carrierKept = 0;   // 'E' or 'F' once the pads have said so
static int idLows = -1, id2Lows = -1;   // how many of the nine readings were low, for the log; -1: not asked
static int lowsOf(int pin) {
  pinMode(pin, INPUT_PULLUP);
  delay(2);
  int lows = 0;
  for (int i = 0; i < 9; i++) {
    lows += digitalRead(pin) == 0;
    delayMicroseconds(250);
  }
  pinMode(pin, INPUT);
  return lows;
}
static void revFPins() {
  PIN_SD_DETECT = 21;
  PIN_CS0 = 17;   // the panel's first driver chip (CSB_M on its cable)
  PIN_CS1 = 18;   // its second (CSB_S)
  PIN_DC = 15;
  PIN_RST = 16;
  PIN_LED = -1;
  PIN_XIAO_LED = -1;
  PIN_I2C_PWR = PIN_42;
  PIN_BS1 = 38;
  PIN_SI2 = 11;
  PIN_SI3 = 14;
  PIN_CHG_PG = 3;
  PIN_CHG_STAT = 39;
  PIN_CHG_CE = 48;
  PIN_QT_FAULT = 47;
}
static Carrier whichBoard() {
  if (esp_reset_reason() == ESP_RST_DEEPSLEEP && (carrierKept == 'E' || carrierKept == 'F')) {
    if (carrierKept == 'F') revFPins();
    return carrierKept == 'F' ? REV_F : REV_E;
  }
  carrierKept = 0;
  idLows = lowsOf(PIN_BOARD_ID);
  if (idLows < 5) {
    carrierKept = 'E';
    return REV_E;
  }
  id2Lows = lowsOf(PIN_BOARD_ID2);
  if (id2Lows < 5) return NOT_KNOWN;
  revFPins();
  carrierKept = 'F';
  return REV_F;
}
static const char *carrierName() { return carrier == REV_F ? "rev F" : carrier == REV_E ? "rev E" : "unknown"; }

// ---------------------------------------------------------------- storage
// How hard the chip drives the clock and data lines it shares between the card and the display (0 weakest,
// 3 strongest; the chip starts at 2). Measured on a rev E board with the Inky plugged in, reading 16,427
// card sectors each time: at 2 about one read in seventy fails (the card sees a clock edge too many), at 0,
// 1 and 3 none does. So 1 it is, set before the card is first spoken to.
const int LINE_DRIVE = 1;
static void driveLines(int strength) {
  for (int pin : {PIN_SCK, PIN_MOSI, PIN_SD_CS}) gpio_set_drive_capability((gpio_num_t)pin, (gpio_drive_cap_t)strength);
}

static bool onCard = false;
static uint8_t cardDrive = 0xFF;
static String cardNote = "no card";

static uint32_t le32(const uint8_t *p) { return p[0] | (p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

// Is there a FAT volume on the card (the only kind this firmware opens)? Reads, never writes. (Mounting
// anything else leaves the SD driver with a stale pointer, so the card is looked at first.)
static bool cardHasFat(uint8_t pdrv, String &kind) {
  static uint8_t sector[512];
  if (!sd_read_raw(pdrv, sector, 0)) {
    kind = "unreadable";
    return false;
  }
  auto fatAt = [&](uint32_t lba) -> int {   // 1 FAT, 0 something else, -1 unreadable
    if (lba && !sd_read_raw(pdrv, sector, lba)) return -1;
    if (!memcmp(sector + 3, "EXFAT   ", 8)) {
      kind = "exFAT";
      return 0;
    }
    bool sig = sector[510] == 0x55 && sector[511] == 0xAA;
    if (sig && (!memcmp(sector + 0x52, "FAT32", 5) || !memcmp(sector + 0x36, "FAT1", 4))) {
      kind = "FAT";
      return 1;
    }
    return 0;
  };
  if (sector[510] != 0x55 || sector[511] != 0xAA) {
    kind = "blank";
    return false;
  }
  if (!memcmp(sector + 3, "EXFAT   ", 8) || !memcmp(sector + 0x52, "FAT32", 5) || !memcmp(sector + 0x36, "FAT1", 4))
    return fatAt(0) == 1;
  if (sector[0x1C2] == 0xEE) {
    kind = "GUID partition table";
    return false;
  }
  uint32_t first = le32(sector + 0x1BE + 8);
  if (!sector[0x1BE + 4]) {
    kind = "no partition";
    return false;
  }
  if (fatAt(first) == 1) return true;
  if (kind.isEmpty() || kind == "blank") kind = "an unknown volume";
  return false;
}

static DSTATUS cardPresent(uint8_t) { return 0; }
static DRESULT cardRead(uint8_t pdrv, uint8_t *buffer, DWORD sector, UINT count);
static DRESULT cardWrite(uint8_t pdrv, const uint8_t *buffer, DWORD sector, UINT count);

// Wakes a card in the slot (so that it ignores the display's traffic on the shared lines from then on)
// and mounts it at /sd when it holds a FAT volume.
static void startCard() {
  if (digitalRead(PIN_SD_DETECT) != 0) {
    cardNote = "slot empty";
    return;
  }
  delay(250);
  uint8_t pdrv = 0xFF;
  for (int tries = 0; tries < 3 && pdrv == 0xFF; tries++) {
    // 10 MHz. The lines also run to the display; with their drive strength at 1 every sector of the card
    // read clean by hand at 10 and at 20 MHz, also during a redraw (23,786 sectors each).
    pdrv = sdcard_init(PIN_SD_CS, &SPI, 10000000);
    if (pdrv == 0xFF) break;
    ff_disk_initialize(pdrv);
    if (sdcard_type(pdrv) == CARD_NONE) {
      sdcard_uninit(pdrv);
      pdrv = 0xFF;
      delay(300);
    }
  }
  if (pdrv == 0xFF) {
    cardNote = "a card is in the slot but does not answer";
    return;
  }
  String kind;
  if (!cardHasFat(pdrv, kind)) {
    cardNote = "the card holds " + kind + ", which this firmware cannot open: format it as FAT32 (MS-DOS FAT) to keep photos on it";
    sdcard_uninit(pdrv);   // it stays awake in SPI mode, off the shared lines
    return;
  }
  // The file system gets this firmware's reads and writes, which try again (see cardRead), and is told the
  // card is there without the driver asking the card before every operation: one command fewer to go wrong.
  static const ff_diskio_impl_t impl = {
      .init = &ff_sd_initialize, .status = &cardPresent, .read = &cardRead, .write = &cardWrite, .ioctl = &ff_sd_ioctl};
  ff_diskio_register(pdrv, &impl);
  if (!sdcard_mount(pdrv, "/sd", 4, false)) {
    cardNote = "the card's FAT volume would not open";
    sdcard_uninit(pdrv);
    return;
  }
  cardDrive = pdrv;
  onCard = true;
  cardNote = "FAT card, " + String((uint32_t)((uint64_t)sdcard_num_sectors(pdrv) * sdcard_sector_size(pdrv) / (1024 * 1024))) + " MB";
}

static uint64_t roomLeft() {
  if (onCard) {
    FATFS *fs;
    DWORD clusters;
    char drive[3] = {(char)('0' + cardDrive), ':', 0};
    if (f_getfree(drive, &clusters, &fs) != FR_OK) return 0;
#if FF_MAX_SS != 512
    uint64_t room = (uint64_t)clusters * fs->csize * fs->ssize;
#else
    uint64_t room = (uint64_t)clusters * fs->csize * 512;
#endif
    const uint64_t reserve = 32ull * 1024 * 1024;
    return room > reserve ? room - reserve : 0;
  }
  uint64_t total = LittleFS.totalBytes(), used = LittleFS.usedBytes();
  const uint64_t reserve = 256 * 1024;   // state.json and the file system's own blocks
  return total > used + reserve ? total - used - reserve : 0;
}

// ---------------------------------------------------------------- card diagnostics
// Asks the card for its status by hand and reads sector 0 over and over, and says how often the answers
// were right. Run with the radio off, with Bluetooth advertising, and on the serial command c.
static uint8_t crc7(const uint8_t *d, int n) {
  uint8_t crc = 0;
  for (int i = 0; i < n; i++) {
    uint8_t b = d[i];
    for (int k = 0; k < 8; k++) {
      crc <<= 1;
      if ((b ^ crc) & 0x80) crc ^= 0x09;
      b <<= 1;
    }
  }
  return crc & 0x7F;
}

static void cardProbe(const char *when) {
  if (!onCard) return;
  const int ROUNDS = 40;
  uint32_t t = millis();
  for (uint32_t hz : {4000000u, 400000u}) {
    int good = 0, shown = 0;
    for (int i = 0; i < ROUNDS; i++) {
      uint8_t got[12];
      uint8_t cmd[6] = {0x4D, 0, 0, 0, 0, 0};
      cmd[5] = (crc7(cmd, 5) << 1) | 1;
      SPI.beginTransaction(SPISettings(hz, MSBFIRST, SPI_MODE0));
      digitalWrite(PIN_SD_CS, LOW);
      int waited = 0;
      while (waited < 4000 && SPI.transfer(0xFF) != 0xFF) waited++;
      SPI.writeBytes(cmd, 6);
      for (int k = 0; k < 12; k++) got[k] = SPI.transfer(0xFF);
      digitalWrite(PIN_SD_CS, HIGH);
      SPI.transfer(0xFF);
      SPI.endTransaction();
      int at = 0;
      while (at < 10 && got[at] == 0xFF) at++;
      bool ok = at < 10 && got[at] == 0 && got[at + 1] == 0;
      for (int k = at + 2; ok && k < 12; k++) ok = got[k] == 0xFF;
      if (ok) good++;
      else if (shown++ < 3)
        say("card probe (%s) %lu Hz: wrong status answer after %d wait bytes: %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x", when,
            (unsigned long)hz, waited, got[0], got[1], got[2], got[3], got[4], got[5], got[6], got[7], got[8], got[9], got[10], got[11]);
      delay(2);
    }
    say("card probe (%s) %lu Hz: status right %d of %d", when, (unsigned long)hz, good, ROUNDS);
  }
  static uint8_t first[512], again[512];
  const int FEW = 20;
  int asked = 0, pairs = 0;
  for (int i = 0; i < FEW; i++)
    if (!ff_sd_status(cardDrive)) asked++;
  for (int i = 0; i < FEW; i++) {
    bool st = !ff_sd_status(cardDrive);
    if (sd_read_raw(cardDrive, again, 0) && st) pairs++;
  }
  say("card probe (%s): the driver's own status check right %d of %d; status check then a read, both right %d of %d", when, asked, FEW, pairs, FEW);
  for (uint32_t sector : {1u, 8192u, 32775u, 1000003u, 20000001u}) {
    int got = 0, alike = 0;
    bool any = false;
    for (int i = 0; i < FEW; i++) {
      if (!sd_read_raw(cardDrive, again, sector)) continue;
      got++;
      if (!any) {
        memcpy(first, again, 512);
        any = true;
      }
      if (!memcmp(first, again, 512)) alike++;
    }
    say("card probe (%s): sector %lu read %d of %d, the same each time %d", when, (unsigned long)sector, got, FEW, alike);
  }
  int readOk = 0, same = 0;
  bool have = false;
  for (int i = 0; i < ROUNDS; i++) {
    if (!sd_read_raw(cardDrive, again, 0)) continue;
    readOk++;
    if (!have) {
      memcpy(first, again, 512);
      have = true;
    }
    if (!memcmp(first, again, 512)) same++;
  }
  say("card probe (%s): sector 0 read %d of %d, the same each time %d, ends %02x %02x (%lu ms in all)", when, readOk, ROUNDS, same, again[510], again[511],
      (unsigned long)(millis() - t));
}

// A sector read by hand, with everything the card said on the way: the driver says nothing when the data
// does not come or comes damaged.
struct HandRead {
  uint8_t r1 = 0xFF, token = 0xFF;
  uint32_t waitMs = 0;
  int waited = 0;
  bool crcOk = false;
};

static uint16_t crc16(const uint8_t *d, size_t n) {
  uint16_t crc = 0;
  for (size_t i = 0; i < n; i++) {
    crc ^= (uint16_t)d[i] << 8;
    for (int k = 0; k < 8; k++) crc = crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1;
  }
  return crc;
}

static uint32_t handHz = 4000000;   // the speed of reads by hand: the serial command h steps it, to try a faster card clock

static bool handRead(uint32_t sector, uint8_t *out, HandRead &h, bool settle = true) {
  uint8_t cmd[6] = {0x51, (uint8_t)(sector >> 24), (uint8_t)(sector >> 16), (uint8_t)(sector >> 8), (uint8_t)sector, 0};
  cmd[5] = (crc7(cmd, 5) << 1) | 1;
  h = HandRead();
  SPI.beginTransaction(SPISettings(handHz, MSBFIRST, SPI_MODE0));
  digitalWrite(PIN_SD_CS, LOW);
  if (settle) {
    while (h.waited < 4000 && SPI.transfer(0xFF) != 0xFF) h.waited++;
  } else {
    SPI.transfer(0xFF);   // as the driver does: one byte, then the command
  }
  SPI.writeBytes(cmd, 6);
  for (int k = 0; k < 10 && (h.r1 & 0x80); k++) h.r1 = SPI.transfer(0xFF);
  if (h.r1 == 0) {
    uint32_t t = millis();
    do {
      h.token = SPI.transfer(0xFF);
    } while (h.token == 0xFF && millis() - t < 3000);
    h.waitMs = millis() - t;
    if (h.token == 0xFE) {
      SPI.transferBytes(nullptr, out, 512);
      uint16_t crc = SPI.transfer16(0xFFFF);
      h.crcOk = crc == crc16(out, 512);
    }
  }
  digitalWrite(PIN_SD_CS, HIGH);
  SPI.transfer(0xFF);
  SPI.endTransaction();
  return h.r1 == 0 && h.token == 0xFE && h.crcOk;
}

static uint16_t le16(const uint8_t *p) { return p[0] | (p[1] << 8); }

// Walks the card's file system by hand (boot sector, file table, the top folder, the photo folder and, when
// asked, every sector of every photo) and names each sector that does not read cleanly or reads slowly.
static void cardScan(bool files) {
  if (!onCard) return;
  static uint8_t sec[512], fat[512], dir[512];
  HandRead h;
  int bad = 0, total = 0;
  uint32_t slowest = 0, t0 = millis();
  int n11 = 0, n01 = 0, nOther = 0, nNoMark = 0, nCrc = 0, nStream = 0;
  auto get = [&](uint32_t sector, uint8_t *out, const char *what) -> bool {
    bool ok = handRead(sector, out, h);
    total++;
    if (h.waitMs > slowest) slowest = h.waitMs;
    if (!ok) {
      bad++;
      if (h.r1 == 0x11) n11++;
      else if (h.r1 == 0x01) n01++;
      else if (h.r1) nOther++;
      else if (h.token != 0xFE) nNoMark++;
      else nCrc++;
    } else if (h.waited) nStream++;
    if (!files && (!ok || h.waitMs > 50 || h.waited))
      say("card scan: %s sector %lu: answer %02x, data mark %02x after %lu ms, %s, %d bytes before the card was quiet", what, (unsigned long)sector, h.r1,
          h.token, (unsigned long)h.waitMs, h.crcOk ? "checksum right" : "CHECKSUM WRONG OR NO DATA", h.waited);
    return ok;
  };
  if (!get(0, sec, "first")) return;
  uint32_t part = memcmp(sec + 0x52, "FAT32", 5) ? le32(sec + 0x1BE + 8) : 0;
  if (!get(part, sec, "boot")) return;
  if (memcmp(sec + 0x52, "FAT32", 5)) {
    say("card scan: not FAT32, nothing more to walk");
    return;
  }
  uint32_t perCluster = sec[13], fatStart = part + le16(sec + 14), fatSize = le32(sec + 36), rootCluster = le32(sec + 44);
  uint32_t dataStart = fatStart + sec[16] * fatSize;
  say("card scan: FAT32 at sector %lu, %lu sectors a cluster, file table at %lu (%lu sectors), top folder in cluster %lu", (unsigned long)part,
      (unsigned long)perCluster, (unsigned long)fatStart, (unsigned long)fatSize, (unsigned long)rootCluster);
  uint32_t fatHeld = 0xFFFFFFFF;
  auto next = [&](uint32_t cluster) -> uint32_t {   // 0 when the chain ends or the table cannot be read
    uint32_t at = fatStart + cluster / 128;
    if (at != fatHeld) {
      if (!get(at, fat, "file table")) {
        fatHeld = 0xFFFFFFFF;
        return 0;
      }
      fatHeld = at;
    }
    uint32_t v = le32(fat + (cluster % 128) * 4) & 0x0FFFFFFF;
    return v >= 2 && v < 0x0FFFFFF8 ? v : 0;
  };
  for (uint32_t i = 0; i < 16; i++) get(fatStart + i, fat, "file table");
  fatHeld = fatStart + 15;
  // the top folder: find the photo folder in it
  uint32_t photoCluster = 0;
  for (uint32_t c = rootCluster, n = 0; c && n < 4 && !photoCluster; c = next(c), n++)
    for (uint32_t i = 0; i < perCluster && !photoCluster; i++) {
      if (!get(dataStart + (c - 2) * perCluster + i, dir, "top folder")) continue;
      for (int e = 0; e < 512; e += 32)
        if (!memcmp(dir + e, "INKYFR~1   ", 11) && (dir[e + 11] & 0x10)) photoCluster = ((uint32_t)le16(dir + e + 20) << 16) | le16(dir + e + 26);
    }
  if (!photoCluster) {
    say("card scan: the photo folder was not found in the top folder (%d sectors read, %d bad)", total, bad);
    return;
  }
  int photosSeen = 0;
  bool ended = false;
  for (uint32_t c = photoCluster, n = 0; c && n < 8 && !ended; c = next(c), n++)
    for (uint32_t i = 0; i < perCluster && !ended; i++) {
      if (!get(dataStart + (c - 2) * perCluster + i, dir, "photo folder")) continue;
      for (int e = 0; e < 512 && !ended; e += 32) {
        if (dir[e] == 0) ended = true;
        else if (dir[e] != 0xE5 && dir[e + 11] != 0x0F && !(dir[e + 11] & 0x18)) {
          photosSeen++;
          if (!files) continue;
          uint32_t first = ((uint32_t)le16(dir + e + 20) << 16) | le16(dir + e + 26), size = le32(dir + e + 28);
          uint32_t left = (size + 511) / 512;
          for (uint32_t fc = first; fc && left; fc = next(fc))
            for (uint32_t k = 0; k < perCluster && left; k++, left--) get(dataStart + (fc - 2) * perCluster + k, sec, "photo");
        }
      }
    }
  say("card scan at %lu Hz: %d files; %d sectors read by hand, %d bad (answer 11: %d, answer 01: %d, other answers: %d, no data mark: %d, checksum wrong: %d), "
      "%d good ones after leftover bytes, slowest %lu ms, %lu ms in all",
      (unsigned long)handHz, photosSeen, total, bad, n11, n01, nOther, nNoMark, nCrc, nStream, (unsigned long)slowest, (unsigned long)(millis() - t0));
}

// ---------------------------------------------------------------- card reads and writes, tried again
// About one card command in a hundred goes wrong on this board (more while the panel redraws). Every one is
// caught, by the card's checksum on what it is sent and the driver's on what it reads, but the driver gives
// up at the first, and a photo is hundreds of sectors. So each read and write is tried again here, after
// the card has been brought back to rest.
static volatile uint32_t cardRetries = 0, cardGaveUp = 0;

static void cardSettle(bool afterWrite) {
  SPI.beginTransaction(SPISettings(4000000, MSBFIRST, SPI_MODE0));
  digitalWrite(PIN_SD_CS, LOW);
  auto quiet = [](uint32_t ms) {
    uint32_t t = millis();
    int run = 0;
    while (run < 16 && millis() - t < ms) run = SPI.transfer(0xFF) == 0xFF ? run + 1 : 0;
  };
  quiet(20);                              // a block it was still sending
  if (afterWrite) SPI.transfer(0xFD);     // a run of blocks it was still waiting for
  quiet(400);                             // and whatever it is still storing
  uint8_t stop[7] = {0x4C, 0, 0, 0, 0, 0, 0xFF};
  stop[5] = (crc7(stop, 5) << 1) | 1;
  SPI.writeBytes(stop, 7);                // a run of blocks it was still sending
  quiet(400);
  digitalWrite(PIN_SD_CS, HIGH);
  SPI.transfer(0xFF);
  SPI.endTransaction();
}

static DRESULT cardRead(uint8_t pdrv, uint8_t *buffer, DWORD sector, UINT count) {
  DRESULT r = RES_ERROR;
  for (int attempt = 0; attempt < 10; attempt++) {
    if (attempt) {
      cardRetries++;
      cardSettle(false);
      if (r == RES_NOTRDY) ff_sd_initialize(pdrv);
      if (attempt > 4) delay(10);
    }
    r = ff_sd_read(pdrv, buffer, sector, count);
    if (r == RES_OK) return r;
  }
  cardGaveUp++;
  return r;
}

static DRESULT cardWrite(uint8_t pdrv, const uint8_t *buffer, DWORD sector, UINT count) {
  DRESULT r = RES_ERROR;
  for (int attempt = 0; attempt < 10; attempt++) {
    if (attempt) {
      cardRetries++;
      cardSettle(true);
      if (r == RES_NOTRDY) ff_sd_initialize(pdrv);
      if (attempt > 4) delay(10);
    }
    r = ff_sd_write(pdrv, buffer, sector, count);
    if (r == RES_OK || r == RES_WRPRT) return r;
  }
  cardGaveUp++;
  return r;
}

// ---------------------------------------------------------------- display power and the panel
static void linesLow() {
  const int p[] = {PIN_CS0, PIN_CS1, PIN_DC, PIN_RST, PIN_SCK, PIN_MOSI, PIN_SD_CS, PIN_LED};
  for (int pin : p) {
    if (pin < 0) continue;
    pinMode(pin, OUTPUT);
    digitalWrite(pin, LOW);
  }
  pinMode(PIN_MISO, INPUT);
  pinMode(PIN_BUSY, INPUT);
  if (carrier == REV_F) {
    // The bus-mode line keeps the pull-up the board gives it, as on Seeed's own driver board. The two data
    // lines this program does not use are left to the panel there too; here a weak pull-down keeps them
    // from floating, and nothing is ever driven into them.
    pinMode(PIN_BS1, INPUT);
    pinMode(PIN_SI2, INPUT_PULLDOWN);
    pinMode(PIN_SI3, INPUT_PULLDOWN);
  }
}

// ---------------------------------------------------------------- dozing
// Two waits make up most of the time the frame is awake for a photo change: the panel's redraw (half a
// minute in which this chip only watches BUSY) and the emptying of the display rail (three seconds). For
// both the chip sleeps lightly: the processor and its clocks stop, the pins keep their levels, memory is
// kept, and the program carries on where it was. That takes about a twentieth of the current of waiting
// awake (an estimate from the chip's data sheet, not measured on this board).
//
// Only while no radio has been started since the last start and no computer is on the USB socket: light
// sleep would take both away. Serial "d" lets it doze with a computer attached, to see it work; the port
// goes away during each doze.
static BLEServer *bleServer;
static String wifiState = "off";   // the hotspot: off, starting, on or failed
static bool hotspotWanted = false;
static uint32_t dozedMs = 0;              // since this start
static bool dozeAttached = false;
// What the frame is doing, kept through a reset (not through a loss of power): a start after a crash, a
// watchdog or a brownout then says what the run before it was in the middle of. Written by both tasks, so it
// names the latest of the two; good enough to tell a crash in a light sleep from one while the panel draws.
RTC_NOINIT_ATTR static uint32_t trailMark;
RTC_NOINIT_ATTR static char trail[96];
RTC_NOINIT_ATTR static uint32_t trailUpMs;      // how long the run had lasted, noted by the loop
RTC_NOINIT_ATTR static uint8_t trailRadio;      // 1: Bluetooth was on; 2: the hotspot too
RTC_NOINIT_ATTR static uint32_t endsUnasked;    // restarts since the power came on that were neither a sleep nor asked for
RTC_NOINIT_ATTR static char lastEnd[176];       // the last of them, in words: kept so that it can be read any time later
static const uint32_t TRAIL = 0x7A11A002;
static void doing(const char *what) {
  strlcpy(trail, what, sizeof(trail));
  trailMark = TRAIL;
}

static const char *resetWords(int reason) {
  switch (reason) {
    case ESP_RST_POWERON: return "power on";
    case ESP_RST_SW: return "a restart by the firmware";
    case ESP_RST_PANIC: return "a crash";
    case ESP_RST_INT_WDT: return "the interrupt watchdog";
    case ESP_RST_TASK_WDT: return "the task watchdog";
    case ESP_RST_WDT: return "another watchdog";
    case ESP_RST_DEEPSLEEP: return "a wake from sleep";
    case ESP_RST_BROWNOUT: return "the supply voltage dipped";
    default: return "another cause";
  }
}
static bool wakeHoldWatched = false;      // the interrupt of setup is on the button that woke the frame
static volatile bool panelWaiting = false;   // the panel is redrawing: nothing to do but wait for BUSY
// Held as they are through a doze, whatever the chip does with its pads: above all the display's power
// and its reset, which must not move while the panel redraws. Pad 42 is rev E's 5 V enable and rev F's
// switch for the I2C pull-ups.
static void keepLines(bool hold) {
  const int kept[] = {PIN_EPD_PWR, PIN_RST, PIN_CS0, PIN_CS1, PIN_SD_CS, PIN_DC, PIN_42};
  for (int pin : kept) {
    if (hold) gpio_hold_en((gpio_num_t)pin);
    else gpio_hold_dis((gpio_num_t)pin);
  }
}

// A computer on the USB socket, now or within the last minute. The port's own answer goes false for
// moments with a computer attached and a program reading (seen in the middle of a redraw on 0.7.0, which
// then dozed and lost the port), so one "no" is not believed.
static bool computerNear() {
  static uint32_t seenAt = 0;
  static bool seen = false;
  if (Serial.isPlugged()) {
    seen = true;
    seenAt = millis();
  }
  return seen && millis() - seenAt < 60000;
}

static bool mayDoze() {
#ifdef INKYFRAME_NO_DOZE
  // a build to tell a fault of the light sleep from any other: PLATFORMIO_BUILD_FLAGS=-DINKYFRAME_NO_DOZE pio run
  return false;
#endif
  bool computer = computerNear();
  return !bleServer && wifiState == "off" && !hotspotWanted && !wakeHoldWatched && (dozeAttached || !computer) && digitalRead(PIN_SW_A) != 0;
}

// Light sleep for up to ms. It ends sooner when button A goes down, and when BUSY reads busyEnds (0 or 1;
// -1: BUSY is not watched).
static void doze(uint32_t ms, int busyEnds) {
  if (ms < 20) {
    delay(ms);
    return;
  }
  keepLines(true);
  gpio_wakeup_enable((gpio_num_t)PIN_SW_A, GPIO_INTR_LOW_LEVEL);
  if (busyEnds >= 0) gpio_wakeup_enable((gpio_num_t)PIN_BUSY, busyEnds ? GPIO_INTR_HIGH_LEVEL : GPIO_INTR_LOW_LEVEL);
  esp_sleep_enable_gpio_wakeup();
  esp_sleep_enable_timer_wakeup((uint64_t)ms * 1000ULL);
  uint32_t t = millis();
  char was[48], mark[sizeof(trail)];
  strlcpy(was, trail, sizeof(was));
  snprintf(mark, sizeof(mark), "in a light sleep, during: %s", was);
  doing(mark);
  esp_light_sleep_start();
  snprintf(mark, sizeof(mark), "just out of a light sleep, during: %s", was);
  doing(mark);
  dozedMs += millis() - t;
  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);   // the long sleep sets its own
  // Waking by a pin makes the chip decide to keep its low-power pin circuits powered in every sleep that
  // follows, the long one too, and that one then prepares its wake line another way (not latched). On
  // 0.7.0 a long sleep after a doze ended at once, twice out of twice, naming a button nobody had pressed;
  // without a doze before it, never. So the choice is handed back to the chip after each doze.
  esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_AUTO);
  gpio_wakeup_disable((gpio_num_t)PIN_SW_A);
  gpio_set_intr_type((gpio_num_t)PIN_SW_A, GPIO_INTR_DISABLE);
  if (busyEnds >= 0) {
    gpio_wakeup_disable((gpio_num_t)PIN_BUSY);
    gpio_set_intr_type((gpio_num_t)PIN_BUSY, GPIO_INTR_DISABLE);
  }
  keepLines(false);
  doing(was);
}

// Waits ms, dozing when that is allowed. Button A pressed meanwhile is seen afterwards, by the loop.
static void rest(uint32_t ms) {
  uint32_t t = millis();
  while (millis() - t < ms) {
    uint32_t left = ms - (millis() - t);
    if (mayDoze()) doze(left, -1);
    else delay(left < 20 ? left : 20);
  }
}

// Rev E: the display rail feeds the panel, the card and the I2C pull-ups. It is switched off and emptied
// first (440 uF and no discharge path but the two I2C lines), so that a card that was half powered starts
// clean, then on for good.
// Rev F: the rail feeds the panel and the card. Its switch empties it when it is off (about 150 ohm into
// some 350 uF by the parts' data sheets: under a tenth of a volt after a fifth of a second; not measured),
// and the I2C pull-ups have a rail of their own, so the I2C lines are left alone here. Whether the rail came
// up is read on the panel's bus-mode line, whose pull-up hangs on it.
static const uint32_t RAIL_EMPTY_MS = 3000, RAIL_EMPTY_F_MS = 600;
static bool powerDisplay(bool afterSleep) {
  const bool f = carrier == REV_F;
  linesLow();
  pinMode(PIN_EPD_PWR, OUTPUT);
  digitalWrite(PIN_EPD_PWR, LOW);
  if (!f) {
    pinMode(PIN_SDA, OUTPUT);
    pinMode(PIN_SCL, OUTPUT);
    digitalWrite(PIN_SDA, LOW);
    digitalWrite(PIN_SCL, LOW);
  }
  uint32_t t = millis();
  while (digitalRead(PIN_BUSY) && millis() - t < 8000) delay(20);
  // Rev E: in full at a wake from sleep too, although the rail was emptied before the sleep: switched on
  // after 50 ms instead, the panel held BUSY low and took no picture until the next restart (4 wakes of 4;
  // with the three seconds, 2 of 2 drew).
  rest(f ? RAIL_EMPTY_F_MS : RAIL_EMPTY_MS);
  if (!f) {
    pinMode(PIN_SDA, INPUT);
    pinMode(PIN_SCL, INPUT);
  }
  digitalWrite(PIN_EPD_PWR, HIGH);
  t = millis();
  bool up = false;
  const int tells = f ? PIN_BS1 : PIN_SDA;
  while (millis() - t < 500 && !(up = digitalRead(tells))) delay(1);
  delay(afterSleep ? 500 : 200);   // a card that was without power for long answers its first commands badly
  digitalWrite(PIN_SD_CS, HIGH);
  digitalWrite(PIN_CS0, HIGH);
  digitalWrite(PIN_CS1, HIGH);
  digitalWrite(PIN_RST, HIGH);
  delay(50);
  return up;
}

const uint8_t SEL0 = 1, SEL1 = 2, BOTH = 3;
static const SPISettings PANEL_SPI(10000000, MSBFIRST, SPI_MODE0);

static void select(uint8_t sel) {
  if (sel & SEL0) digitalWrite(PIN_CS0, LOW);
  if (sel & SEL1) digitalWrite(PIN_CS1, LOW);
}
static void deselect() {
  digitalWrite(PIN_CS0, HIGH);
  digitalWrite(PIN_CS1, HIGH);
}

// One command, in a bus transaction of its own: the card shares the lines and gets them in between.
static void command(uint8_t c, uint8_t sel, const uint8_t *data = nullptr, size_t n = 0) {
  SPI.beginTransaction(PANEL_SPI);
  select(sel);
  digitalWrite(PIN_DC, LOW);
  SPI.transfer(c);
  if (n) {
    digitalWrite(PIN_DC, HIGH);
    SPI.writeBytes(data, n);
  }
  deselect();
  digitalWrite(PIN_DC, LOW);
  SPI.endTransaction();
}
#define CMD(c, sel, ...)                \
  do {                                  \
    const uint8_t d_[] = {__VA_ARGS__}; \
    command(c, sel, d_, sizeof(d_));    \
  } while (0)

// BUSY is low while the panel works. Waits for it to go high; the wait in ms, or -1.
static long busyWait(uint32_t timeoutMs) {
  uint32_t t = millis();
  while (digitalRead(PIN_BUSY) == 0) {
    if (millis() - t > timeoutMs) return -1;
    vTaskDelay(pdMS_TO_TICKS(5));
  }
  return millis() - t;
}

// Half the picture to one controller, in one transaction: the card must not use the clock while the
// controller is listening.
static void sendHalf(uint8_t sel, const uint8_t *bytes) {
  SPI.beginTransaction(PANEL_SPI);
  select(sel);
  digitalWrite(PIN_DC, LOW);
  SPI.transfer(0x10);
  digitalWrite(PIN_DC, HIGH);
  const size_t half = photo::FRAME_BYTES / 2, step = 4800;
  for (size_t at = 0; at < half; at += step) SPI.writeBytes(bytes + at, step);
  deselect();
  digitalWrite(PIN_DC, LOW);
  SPI.endTransaction();
}

// Rev E, the Inky: the sequence of Pimoroni's inky_el133uf1.py.
//
// Rev F, the bare panel (Seeed's T133A01): the sequence of Seeed's own driver for it (Seeed_GFX,
// TFT_Drivers/T133A01_Defines.h), which Seeed runs on a board with the drive circuit that rev F copies. It is
// the Inky's sequence but for four things: the commands 0x03 (one to each driver chip) and 0xA4 are not
// sent, 0xE0 comes last instead of in the middle, and the second byte of the panel setting (command 0x00) is
// 0x69 where Pimoroni sends 0x6B. The picture goes out the same way on both: 1600 rows, the left 600 dots
// of each to the first driver chip and the right 600 to the second, so the phone's photos need no change.
// What the one bit in the panel setting does is in no paper this was written from. Serial "m" swaps the two
// values until the next start, for a look at a panel that draws mirrored or wrong.
//
// Returns whether the panel answered at every step.
static uint8_t panelSetting2 = 0x69;   // rev F only
static bool drawPanel(const uint8_t *frame, String &note) {
  const bool bare = carrier == REV_F;
  digitalWrite(PIN_RST, LOW);
  vTaskDelay(pdMS_TO_TICKS(30));
  digitalWrite(PIN_RST, HIGH);
  vTaskDelay(pdMS_TO_TICKS(300));
  if (busyWait(1000) < 0) note += "BUSY stayed low after reset; ";

  CMD(0x74, SEL0, 0x00, 0x0C, 0x0C, 0xD9, 0xDD, 0xDD, 0x15, 0x15, 0x55);
  CMD(0xF0, BOTH, 0x49, 0x55, 0x13, 0x5D, 0x05, 0x10);
  if (bare) {
    CMD(0x00, BOTH, 0xDF, panelSetting2);
    CMD(0x30, BOTH, 0x08);
    CMD(0xA5, SEL0, 0x44, 0x54, 0x00);
    CMD(0x50, BOTH, 0x37);
    CMD(0x60, BOTH, 0x03, 0x03);
    CMD(0x86, BOTH, 0x10);
    CMD(0xE3, BOTH, 0x22);
    CMD(0x61, BOTH, 0x04, 0xB0, 0x03, 0x20);
  } else {
    CMD(0x00, BOTH, 0xDF, 0x6B);
    CMD(0xA5, SEL0, 0x44, 0x54, 0x00);
    CMD(0x30, BOTH, 0x08);
    CMD(0x50, BOTH, 0x37);
    CMD(0x60, BOTH, 0x03, 0x03);
    CMD(0x03, SEL0, 0x00, 0xC0, 0x03, 0xA8);
    CMD(0x03, SEL1, 0x00, 0xC0, 0x03, 0x9A);
    CMD(0x86, BOTH, 0x10);
    CMD(0xE3, BOTH, 0x22);
    CMD(0xE0, BOTH, 0x01);
    CMD(0x61, BOTH, 0x04, 0xB0, 0x03, 0x20);
    CMD(0xA4, SEL0, 0x03, 0x00, 0x01, 0x03, 0x00, 0x03, 0x00, 0x00, 0x00);
  }
  CMD(0x01, SEL0, 0x0F, 0x00, 0x28, 0x2C, 0x28, 0x38);
  CMD(0xB6, SEL0, 0x07);
  CMD(0x06, SEL0, 0xE0, 0x20);
  CMD(0xB7, SEL0, 0x01);
  CMD(0x05, SEL0, 0xE0, 0x20);
  CMD(0xB0, SEL0, 0x01);
  CMD(0xB1, SEL0, 0x02);
  if (bare) {
    CMD(0xE0, BOTH, 0x01);
    vTaskDelay(pdMS_TO_TICKS(10));
    if (busyWait(1000) < 0) note += "BUSY stayed low after the settings; ";
    vTaskDelay(pdMS_TO_TICKS(10));
  }

  doing("panel: sending the picture");
  sendHalf(SEL0, frame);
  sendHalf(SEL1, frame + photo::FRAME_BYTES / 2);

  doing("panel: switching its power on");
  command(0x04, BOTH);   // power on
  vTaskDelay(pdMS_TO_TICKS(bare ? 10 : 5));
  bool ok = true;
  if (busyWait(2000) < 0) {
    ok = false;
    note += "BUSY stayed low after power-on; ";
  }
  if (bare) vTaskDelay(pdMS_TO_TICKS(30));   // Seeed's pause between the two
  CMD(0x12, BOTH, 0x00);   // refresh: BUSY drops while the panel redraws and comes back when it is done
  doing("panel: redrawing");
  uint32_t t = millis();
  long fell = -1, done = -1;
  while (millis() - t < 5000) {
    if (digitalRead(PIN_BUSY) == 0) {
      fell = millis() - t;
      break;
    }
    vTaskDelay(1);
  }
  if (fell < 0) {
    ok = false;
    note += "BUSY never went low after the refresh command; ";
    vTaskDelay(pdMS_TO_TICKS(45000));   // in case it is redrawing after all: never cut it off in the middle
  } else {
    panelWaiting = true;   // the loop may doze until BUSY comes back (tickDoze)
    while (millis() - t < 70000) {
      if (digitalRead(PIN_BUSY)) {
        done = millis() - t;
        break;
      }
      vTaskDelay(pdMS_TO_TICKS(10));
    }
    panelWaiting = false;
    doing("running");
    if (done < 0) {
      ok = false;
      note += "BUSY still low 70 s after the refresh command; ";
    } else {
      note += "redraw " + String(done / 1000.0, 1) + " s; ";
    }
  }
  if (done >= 0 || fell < 0) {   // never power off in the middle of a refresh
    if (bare) vTaskDelay(pdMS_TO_TICKS(30));
    CMD(0x02, BOTH, 0x00);
    vTaskDelay(pdMS_TO_TICKS(bare ? 10 : 5));
    busyWait(2000);
  }
  return ok;
}

// The panel has a task of its own: a redraw takes half a minute, and the phone is answered meanwhile.
static uint8_t *panelFrame;           // 960,000 bytes, filled by the loop while the panel is idle
static TaskHandle_t panelTask;
static volatile bool panelBusy = false, panelDone = false, panelOk = false;
static String panelNote;

static void panelLoop(void *) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    String note;
    bool ok = drawPanel(panelFrame, note);
    panelNote = note;
    panelOk = ok;
    panelDone = true;
  }
}

// Kept across a restart (not a power cut): set while a redraw runs, so that a redraw which ends in a reset
// (a supply that sags) is not started again straight away, over and over.
RTC_NOINIT_ATTR uint32_t drawGuard;
const uint32_t GUARD = 0xD7A31E55;

// ---------------------------------------------------------------- the board, for the frame's logic
static BLECharacteristic *txChar;
static volatile bool congested = false;

static uint32_t hotspotTouched = 0;
static HotspotDetails hotspot;
static httpd_handle_t http = nullptr;
static int batteryPercent = -1;
static const int HOTSPOT_IDLE = 180;

struct Board : Env {
  int64_t now() override { return (int64_t)time(nullptr); }
  uint32_t millis() override { return ::millis(); }
  void random(uint8_t *out, size_t n) override { esp_fill_random(out, n); }
  uint64_t freeBytes() override { return roomLeft(); }
  void setClock(int64_t seconds) override {
    struct timeval tv = {(time_t)seconds, 0};
    settimeofday(&tv, nullptr);
    say("clock set by a phone");
  }
  void send(const uint8_t *fragment, size_t n) override {
    if (!txChar || bleServer->getConnectedCount() == 0) return;
    uint32_t t = ::millis();
    while (congested && ::millis() - t < 2000) vTaskDelay(2);
    if (::millis() - t > 200) say("Bluetooth: waited %lu ms for the link to take a notification", (unsigned long)(::millis() - t));
    txChar->setValue((uint8_t *)fragment, n);
    txChar->notify();
    static uint8_t sent = 0;
    if (++sent % 4 == 0) vTaskDelay(1);
  }
  uint8_t *bigAlloc(size_t n) override { return (uint8_t *)ps_malloc(n); }
  void bigFree(void *p) override { free(p); }
  int battery() override { return batteryPercent; }
  bool hotspotStart(HotspotDetails &d) override {
    hotspotTouched = ::millis();
    if (wifiState == "off" || wifiState == "failed") {   // a new network; one that is up (or coming up) stays as it is
      static const char letters[] = "abcdefghjkmnpqrstuvwxyz23456789";
      uint8_t raw[16];
      esp_fill_random(raw, sizeof(raw));
      hotspot = HotspotDetails();
      hotspot.ssid = "inkyFrame-";
      for (int i = 0; i < 4; i++) hotspot.ssid += letters[raw[i] % (sizeof(letters) - 1)];
      esp_fill_random(raw, sizeof(raw));
      hotspot.token = crypto::hex(raw, sizeof(raw));
      hotspot.psk = "";   // an open network, as on the Pi: uploads need the token
      hotspot.url = "http://192.168.4.1";
      hotspot.idle = HOTSPOT_IDLE;
      wifiState = "starting";
    }
    hotspotWanted = true;
    d = hotspot;
    return true;
  }
  void hotspotStop() override { hotspotWanted = false; }
  const char *hotspotState() override { return wifiState.c_str(); }
  void log(const char *line) override { say("%s", line); }
};

static Board board;
static Store *store;
static Rotator *rotator;
static Service *service;

// ---------------------------------------------------------------- awake, asleep
// The radio is off until button A is pressed. A press starts Bluetooth; the frame then stays up while it
// is used and for a while after. With the radio off the frame sleeps whenever it has nothing to draw: the
// clock wakes it for the next change, button A wakes it sooner. (tickSleep, further down.)
static bool reachable = false;            // Bluetooth is on: a phone can find the frame
static volatile uint32_t lastActive = 0;  // millis of the last press, of the last thing a phone did
static void reach();

// Kept through a sleep and a restart, not through a power cut.
struct Naps {
  uint32_t mark;
  uint32_t byClock, byButton;   // times woken
  uint32_t asleep, awake;       // seconds, since the power came on
  uint32_t dozed;               // seconds of the awake time spent in light sleep (see doze)
  uint32_t drawn, notDrawn;     // redraws that the panel took, and that it did not
  int64_t sleptAt;
  char onPanel[48];             // what the panel shows: it keeps its picture with the power off
};
RTC_NOINIT_ATTR Naps naps;
const uint32_t NAP_MARK = 0x51EE9A04;   // a new number whenever Naps changes its shape

// ---------------------------------------------------------------- pace
// The processor runs at 80 MHz, the least Bluetooth allows, and at 240 MHz only while there is work: a phone
// talking, the frame's Wi-Fi up, a photo being unpacked for the panel. Waiting costs about a third as much.
static uint32_t lastWork = 0;
static bool fastNow = true;
static const uint32_t WORK_TAIL = 5000;   // ms at full speed after the last piece of work

static void work() {
  lastWork = millis();
  if (!fastNow) {
    setCpuFrequencyMhz(240);
    fastNow = true;
  }
}

static void tickPace() {
  if (wifiState != "off") lastWork = millis();
  if (fastNow && millis() - lastWork > WORK_TAIL) {
    setCpuFrequencyMhz(80);
    fastNow = false;
  }
}

// ---------------------------------------------------------------- Bluetooth
#define SERVICE_UUID "8f2c29d1-af8b-4b48-baca-0ac479dfc34a"
#define RX_UUID "8f2c0001-af8b-4b48-baca-0ac479dfc34a"
#define TX_UUID "8f2c0002-af8b-4b48-baca-0ac479dfc34a"
#define DATA_UUID "8f2c0003-af8b-4b48-baca-0ac479dfc34a"

// What arrives over the air waits here, in order, for the loop: a kind byte (R, D, or X for a phone that
// went away) and the bytes written.
static MessageBufferHandle_t inbox;

static void post(uint8_t kind, const uint8_t *data, size_t n) {
  static uint8_t item[520];
  if (n > sizeof(item) - 1) n = sizeof(item) - 1;
  item[0] = kind;
  if (n) memcpy(item + 1, data, n);
  if (xMessageBufferSend(inbox, item, n + 1, pdMS_TO_TICKS(1000)) == 0) say("Bluetooth: inbox full, a write was lost");
}

struct Written : BLECharacteristicCallbacks {
  uint8_t kind;
  explicit Written(uint8_t k) : kind(k) {}
  void onWrite(BLECharacteristic *c) override { post(kind, c->getData(), c->getLength()); }
};

// The frame says it is there ten times a second for a minute after it starts, after a phone leaves and
// after button A is pressed, so that the app finds it at once; then once a second, which the radio does at a
// tenth of the cost and an iPhone with the app open still finds within a few seconds.
static bool advFast = false;
static uint32_t advSince = 0;
static volatile bool advKick = false;   // set from any task: advertise quickly again
static const uint32_t ADV_QUICK = 60000;

static void advertise(bool fast) {
  BLEAdvertising *adv = BLEDevice::getAdvertising();
  adv->stop();
  adv->setMinInterval(fast ? 0x00A0 : 0x0640);   // 100 ms : 1000 ms, in steps of 0.625 ms
  adv->setMaxInterval(fast ? 0x00F4 : 0x0664);   // 152.5 ms : 1022.5 ms
  adv->start();
  advFast = fast;
  advSince = millis();
}

struct Links : BLEServerCallbacks {
  void onConnect(BLEServer *s) override {
    lastActive = millis();
    say("Bluetooth: a phone connected");
  }
  void onDisconnect(BLEServer *s) override {
    say("Bluetooth: the phone went away");
    post('X', nullptr, 0);
    congested = false;
    advKick = true;
  }
};

static void gattsEvents(esp_gatts_cb_event_t event, esp_gatt_if_t, esp_ble_gatts_cb_param_t *param) {
  if (event == ESP_GATTS_CONGEST_EVT) congested = param->congest.congested;
}

static void startBluetooth() {
  doing("starting Bluetooth");
  // the frame's own name, such as "inkyFrame 336E", and not the name it was given in the app: it tells frames
  // apart in a list of those in range, fits the scan response whatever the frame is called, and never changes
  std::string name = store->ownName();
  BLEDevice::init(name);
  BLEDevice::setMTU(517);
  BLEDevice::setCustomGattsHandler(gattsEvents);
  bleServer = BLEDevice::createServer();
  bleServer->setCallbacks(new Links());
  BLEService *svc = bleServer->createService(SERVICE_UUID);
  BLECharacteristic *rx = svc->createCharacteristic(RX_UUID, BLECharacteristic::PROPERTY_WRITE);
  txChar = svc->createCharacteristic(TX_UUID, BLECharacteristic::PROPERTY_NOTIFY);
  txChar->addDescriptor(new BLE2902());
  BLECharacteristic *data = svc->createCharacteristic(DATA_UUID, BLECharacteristic::PROPERTY_WRITE_NR);
  rx->setCallbacks(new Written('R'));
  data->setCallbacks(new Written('D'));
  svc->start();
  // the service in the advertisement (the app scans for it), the name in the scan response: both do not fit in one
  BLEAdvertising *adv = BLEDevice::getAdvertising();
  BLEAdvertisementData advData, scanData;
  advData.setFlags(0x06);
  advData.setCompleteServices(BLEUUID(SERVICE_UUID));
  scanData.setName(name);
  adv->setAdvertisementData(advData);
  adv->setScanResponseData(scanData);
  advertise(true);
  doing("running, Bluetooth on");
}

static void reach() {
  lastActive = millis();
  if (reachable) return;
  reachable = true;
  if (!bleServer) startBluetooth();
  else advertise(true);
  say("Bluetooth: on, advertising as %s", store->ownName().c_str());
}

// With a computer on the USB socket the frame does not sleep: the radio alone goes off again.
static void radioOff() {
  reachable = false;
  BLEDevice::getAdvertising()->stop();
  if (bleServer->getConnectedCount()) bleServer->disconnect(bleServer->getConnId());
  say("Bluetooth: off again until button A is pressed");
}

static void tickAdvertising() {
  if (!reachable) {
    if (advKick && bleServer) BLEDevice::getAdvertising()->stop();   // the phone that was sent away has gone
    advKick = false;
    return;
  }
  if (bleServer->getConnectedCount() != 0) {
    advKick = false;
    return;
  }
  if (advKick) {
    advKick = false;
    advertise(true);
  } else if (advFast && millis() - advSince > ADV_QUICK) {
    advertise(false);
    say("Bluetooth: advertising once a second from now on");
  }
}

// Handles what phones wrote. Waits up to waitMs for the first write: this is where the loop rests.
static void drainInbox(uint32_t waitMs) {
  static uint8_t item[520];
  for (int i = 0; i < 64; i++) {
    size_t n = xMessageBufferReceive(inbox, item, sizeof(item), i ? 0 : pdMS_TO_TICKS(waitMs));
    if (!n) return;
    work();
    if (item[0] != 'X') lastActive = millis();   // a phone that leaves is not a phone that asks
    Held held;
    if (item[0] == 'R') service->onRx(item + 1, n - 1);
    else if (item[0] == 'D') service->onData(item + 1, n - 1);
    else service->disconnected();
  }
}

// ---------------------------------------------------------------- the hotspot's HTTP server
static bool tokenOk(httpd_req_t *req) {
  char got[80] = {0};
  if (httpd_req_get_hdr_value_str(req, "X-Frame-Token", got, sizeof(got)) != ESP_OK) return false;
  const std::string &want = hotspot.token;
  if (strlen(got) != want.size()) return false;
  uint8_t diff = 0;
  for (size_t i = 0; i < want.size(); i++) diff |= got[i] ^ want[i];
  return diff == 0;
}

static esp_err_t answer(httpd_req_t *req, const char *status, const String &json) {
  httpd_resp_set_status(req, status);
  httpd_resp_set_type(req, "application/json");
  return httpd_resp_send(req, json.c_str(), json.length());
}

static esp_err_t onPing(httpd_req_t *req) { return answer(req, "200 OK", "{\"ok\":true}"); }

static esp_err_t onPut(httpd_req_t *req) {
  if (!tokenOk(req)) return answer(req, "403 Forbidden", "{\"e\":\"unpaired\"}");
  hotspotTouched = millis();
  size_t size = req->content_len;
  if (size < 16 || size > photo::FILE_MAX) return answer(req, "400 Bad Request", "{\"e\":\"bad_photo\"}");
  uint8_t *data = (uint8_t *)ps_malloc(size);
  if (!data) return answer(req, "500 Internal Server Error", "{\"e\":\"busy\"}");
  size_t got = 0;
  int timeouts = 0;
  while (got < size) {
    int n = httpd_req_recv(req, (char *)data + got, size - got);
    if (n == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 5) continue;
    if (n <= 0) {
      free(data);
      return ESP_FAIL;
    }
    got += n;
    hotspotTouched = millis();
  }
  std::string ident;
  bool had = false;
  const char *err;
  {
    Held held;
    err = service->keep(data, size, ident, had);
  }
  free(data);
  hotspotTouched = millis();
  if (err) {
    say("hotspot: a photo was refused (%s)", err);
    return answer(req, !strcmp(err, "full") ? "507 Insufficient Storage" : "400 Bad Request", String("{\"e\":\"") + err + "\"}");
  }
  say("hotspot: photo %s %s", ident.c_str(), had ? "was already here" : "kept");
  return answer(req, "200 OK", String("{\"id\":\"") + ident.c_str() + "\",\"have\":" + (had ? "true" : "false") + "}");
}

static esp_err_t onGet(httpd_req_t *req) {
  if (!tokenOk(req)) return answer(req, "403 Forbidden", "{\"e\":\"unpaired\"}");
  hotspotTouched = millis();
  std::string ident = req->uri + strlen("/photo/");
  size_t q = ident.find('?');
  if (q != std::string::npos) ident.resize(q);
  uint8_t *data = nullptr;
  size_t n = 0;
  {
    Held held;
    if (store->has(ident)) data = store->read(ident, n);
  }
  if (!data) {
    say("hotspot: photo %s asked for, not here", ident.c_str());
    return answer(req, "404 Not Found", "{\"e\":\"not_found\"}");
  }
  say("hotspot: sending photo %s", ident.c_str());
  httpd_resp_set_type(req, "application/octet-stream");
  esp_err_t rc = httpd_resp_send(req, (const char *)data, n);
  free(data);
  hotspotTouched = millis();
  return rc;
}

static bool startHttp() {
  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  cfg.uri_match_fn = httpd_uri_match_wildcard;
  cfg.stack_size = 10240;
  cfg.recv_wait_timeout = 10;
  cfg.send_wait_timeout = 10;
  cfg.lru_purge_enable = true;
  if (httpd_start(&http, &cfg) != ESP_OK) return false;
  httpd_uri_t ping = {"/ping", HTTP_GET, onPing, nullptr};
  httpd_uri_t put = {"/photo", HTTP_PUT, onPut, nullptr};
  httpd_uri_t get = {"/photo/*", HTTP_GET, onGet, nullptr};
  httpd_register_uri_handler(http, &ping);
  httpd_register_uri_handler(http, &put);
  httpd_register_uri_handler(http, &get);
  return true;
}

// Brings the network up or down when asked; the work is done here, outside the lock, because stopping the
// HTTP server waits for a request that may be waiting for the lock.
static void tickHotspot() {
  bool running = wifiState == "on";
  if (hotspotWanted && running && millis() - hotspotTouched > HOTSPOT_IDLE * 1000UL) {
    say("hotspot idle, turning it off");
    hotspotWanted = false;
  }
  if (hotspotWanted && wifiState == "starting") {
    WiFi.mode(WIFI_AP);
    bool ok = WiFi.softAP(hotspot.ssid.c_str(), nullptr, 6, 0, 4) && startHttp();   // 192.168.4.1
    if (ok) {
      wifiState = "on";
      hotspotTouched = millis();
      say("hotspot %s is up", hotspot.ssid.c_str());
    } else {
      say("hotspot failed to start");
      hotspotWanted = false;
      if (http) httpd_stop(http);
      http = nullptr;
      WiFi.softAPdisconnect(true);
      wifiState = "failed";
    }
  } else if (!hotspotWanted && (running || wifiState == "starting")) {
    if (http) httpd_stop(http);
    http = nullptr;
    WiFi.softAPdisconnect(true);   // the radio stays initialised: taking Wi-Fi down fully next to Bluetooth timed out
    wifiState = "off";
    say("hotspot off");
  }
}

// ---------------------------------------------------------------- battery gauge (MAX17048 at 0x36)
static bool wireUp = false;
static const int LOW_BATTERY = 15;   // percent
static bool batteryLow = false;
static float batteryRate = 0;          // percent an hour by the gauge's own reckoning: above zero while charging

// Rev F: the pull-ups of the I2C bus and the sensor socket hang on a switch of their own, which is off
// through every sleep, so that a sensor board costs no battery then. It goes on before the first word on
// the bus and stays on while the frame is awake. Its fault line goes low when the socket draws more than
// the switch lets through (about a quarter of an amp). The switch is then turned off until the next start,
// and the battery level is unknown for as long: the gauge is on the same bus. (The gauge itself is fed by
// the battery and never told to sleep: this program leaves the EnSleep bit of its MODE register alone.)
static bool busOn = false, socketFault = false;
static bool busPower() {   // true: the bus can be used
  if (carrier != REV_F) return true;
  if (socketFault) return false;
  if (!busOn) {
    pinMode(PIN_I2C_PWR, OUTPUT);
    digitalWrite(PIN_I2C_PWR, HIGH);
    busOn = true;
    delay(20);   // the switch takes a few ms to come on, and nine or so to report a fault
  }
  if (digitalRead(PIN_QT_FAULT) == 0) {
    socketFault = true;
    busOn = false;
    digitalWrite(PIN_I2C_PWR, LOW);
    say("sensor socket: it draws more than its switch allows, so its power is off until the next start; the battery level cannot be read meanwhile");
    return false;
  }
  return true;
}

static int gaugeRead(uint8_t reg) {   // a 16-bit register, or -1
  Wire.beginTransmission(0x36);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0 || Wire.requestFrom(0x36, 2) != 2) return -1;
  int hi = Wire.read();
  return (hi << 8) | Wire.read();
}

// The gauge learns the cell from the moment it is powered. On rev E, with USB on the XIAO and no cell, it
// is fed the XIAO's 3.3 V and settles on 0 %; a cell plugged in later then still reads near 0 %. So a low
// figure with a full-looking cell makes it start its estimate over (quick-start), and about 3.3 V at 0 %
// counts as no cell at all (battery unknown). (On rev F a supply without a cell shows as a full cell: the
// charger then holds the battery line at its end voltage.)
static void readBattery() {
  static int quickStarts = 0;
  if (!busPower()) {
    batteryPercent = -1;
    return;
  }
  if (!wireUp) {
    wireUp = Wire.begin(PIN_SDA, PIN_SCL, 100000);
    Wire.setTimeOut(20);
  }
  int vcell = gaugeRead(0x02), soc = gaugeRead(0x04);
  if (vcell < 0 || soc < 0) {
    batteryPercent = -1;
    return;
  }
  float volts = vcell * 78.125e-6f;
  int whole = soc >> 8;
  int crate = gaugeRead(0x16);
  batteryRate = crate < 0 ? 0 : (int16_t)crate * 0.208f;
  if (whole < 5 && volts > 3.6f && quickStarts < 3) {
    quickStarts++;
    Wire.beginTransmission(0x36);
    Wire.write(0x06);
    Wire.write(0x40);   // MODE: quick-start
    Wire.write(0x00);
    Wire.endTransmission();
    delay(300);
    soc = gaugeRead(0x04);
    whole = soc < 0 ? 0 : soc >> 8;
    say("battery gauge: %.2f V read as under 5 %%, so it started its estimate over: now %d %%", volts, whole);
  }
  int before = batteryPercent;
  batteryPercent = (whole == 0 && volts < 3.35f) ? -1 : (whole > 100 ? 100 : whole);
  if (batteryPercent != before) say("battery: %.2f V, %s", volts, batteryPercent < 0 ? "no cell (level unknown)" : (String(batteryPercent) + " %").c_str());
  // low: a small red battery goes on the panel, drawn over the photo at once; it goes at the next change
  // once the cell is back over 20 %
  bool wasLow = batteryLow;
  if (batteryPercent >= 0 && batteryPercent <= LOW_BATTERY) batteryLow = true;
  else if (batteryPercent < 0 || batteryPercent >= LOW_BATTERY + 5) batteryLow = false;
  if (batteryLow && !wasLow && rotator) {
    say("battery low: the panel shows a red battery");
    Held held;
    rotator->redraw();
  }
}

// ---------------------------------------------------------------- rev F: the charger's two lines
// One is low while a supply is connected (USB or the screw terminal). The other is low while the battery
// charges, high when it is full or nothing is connected, and blinks once a second when the charger has
// stopped on a fault. The fault to expect is its ten-hour limit, which a large battery can reach shortly
// before it is full at the board's lower charge currents. Raising the enable line for a moment starts the
// charge afresh. This program does that when it sees the blinking with a supply connected, twice at most
// for as long as the supply stays, so that a battery which never fills is not charged without end. It
// only looks while the frame is awake: a sleeping frame leaves the charger to itself.
RTC_DATA_ATTR static uint8_t chargeRestarts = 0;   // kept through a sleep
static const char *chargerNow = "not read yet";
static void tickCharger() {
  if (carrier != REV_F) return;
  static uint32_t lastSample = 0, levels = 0, faultSince = 0;
  static int samples = 0;
  uint32_t now = millis();
  if (now - lastSample < 100) return;
  if (now - lastSample > 300) samples = 0;   // a gap (a doze, heavy work): begin again, the blinking is told by its rhythm
  lastSample = now;
  levels = (levels << 1) | (digitalRead(PIN_CHG_STAT) == 0 ? 1u : 0u);
  if (++samples < 25) return;   // 2.5 s without a gap: two and a half of the charger's blinks
  samples = 25;
  uint32_t window = levels & 0x1FFFFFF;
  int changes = __builtin_popcount((window ^ (window >> 1)) & 0xFFFFFF);
  bool supply = digitalRead(PIN_CHG_PG) == 0;
  // one change is the charger starting or finishing; a blink shows as four or five in this window
  const char *state = !supply ? "no supply" : changes >= 3 ? "stopped on a fault" : changes ? chargerNow
                      : (window & 1) ? "charging" : "not charging (full)";
  if (state != chargerNow) {
    chargerNow = state;
    say("charger: %s", state);
  }
  if (!supply) {
    chargeRestarts = 0;
    faultSince = 0;
    return;
  }
  if (changes < 3) {
    faultSince = 0;
    return;
  }
  if (!faultSince) faultSince = now ? now : 1;
  if (now - faultSince < 5000 || chargeRestarts >= 2) return;
  chargeRestarts++;
  say("charger: starting the charge afresh (%d of 2 for this supply)", (int)chargeRestarts);
  pinMode(PIN_CHG_CE, OUTPUT);
  digitalWrite(PIN_CHG_CE, HIGH);
  delay(200);
  pinMode(PIN_CHG_CE, INPUT);   // released: the board's own resistor holds it low
  faultSince = 0;
  samples = 0;
}

// ---------------------------------------------------------------- the button
// A press pulls the line to ground; it counts once the line has been low for 30 ms.
//
// Button A does everything a frame needs from a finger (core/buttons.h tells the three apart):
//   a press            wakes the frame: Bluetooth comes on, the photo stays. With the frame already awake
//                      (Bluetooth on), a press shows the next photo.
//   held two seconds   and let go: pairing is open for two minutes. From a sleeping frame too, in one go.
//   held ten seconds   the frame is reset: every phone, photo and setting is gone.
// The Inky has three more buttons (B, C and D). Their lines are never read, and they wake nothing.
struct Button {
  bool down;
  uint32_t since;
  bool woke;        // this press found the radio off: it wakes, and does nothing more
  Hold hold;
};
static Button button;

// Going down: the frame wakes at once, whatever the hold turns out to be.
static void heldDown(uint32_t since) {
  if (!button.hold.watching()) {   // not a finger that slipped for an instant during a hold
    say("button A");
    button.woke = !reachable;
  }
  advKick = true;
  work();
  reach();
  button.hold.edge(true, since);
}

static void asked(Hold::Asked what) {
  if (what == Hold::NOTHING) return;
  work();
  Held held;
  if (what == Hold::PRESS) {
    if (button.woke) say("button A woke the frame; pressed again while Bluetooth is on, it shows the next photo");
    else {
      say("button A: the next photo");
      rotator->step(+1);
    }
  } else if (what == Hold::PAIR) {
    say("button A held two seconds: pairing is open");
    service->openPairing();
  } else {
    say("button A held ten seconds: every phone, photo and setting is gone");
    service->reset();
  }
}

static void pollButton() {
  uint32_t now = millis();
  bool low = digitalRead(PIN_SW_A) == 0;
  if (!low) {
    if (button.down) button.hold.edge(false, now);
    button.down = false;
    button.since = 0;
  } else if (!button.down) {
    if (!button.since) button.since = now ? now : 1;
    else if (now - button.since >= 30) {
      button.down = true;
      heldDown(button.since);
    }
  }
  asked(button.hold.tick(now));
}

// The press that woke the frame from its sleep began before this program started, and the start takes
// seconds (the display rail alone is emptied for three). So that a hold begun on a sleeping frame still
// counts in full, the moment the button comes up is caught by an interrupt from the first lines of setup.
static volatile uint32_t wakeLetGo = 0;   // millis when it came up, 0 while it is down
static void ARDUINO_ISR_ATTR onWakeLetGo() {
  if (!wakeLetGo) wakeLetGo = millis() | 1;
}
// The chip's own start, from the press to this program's clock at zero. An estimate, not measured.
static const uint32_t WAKE_LATENCY = 300;

// What the lines to the panel read right now, for the log when the panel does not answer: outputs read
// back what the pad carries, so a line that cannot move shows.
static void sayLines(const char *when) {
  int reset = digitalRead(PIN_RST);
  digitalWrite(PIN_RST, !reset);
  delay(2);
  int other = digitalRead(PIN_RST), busyOther = digitalRead(PIN_BUSY);
  digitalWrite(PIN_RST, reset);
  delay(2);
  say("panel lines %s: BUSY %d, RESET %d (set the other way it reads %d, and BUSY %d), DC %d, CS0 %d, CS1 %d, card select %d, display power %d, SDA %d, SCL %d",
      when, digitalRead(PIN_BUSY), reset, other, busyOther, digitalRead(PIN_DC), digitalRead(PIN_CS0), digitalRead(PIN_CS1), digitalRead(PIN_SD_CS),
      digitalRead(PIN_EPD_PWR), digitalRead(PIN_SDA), digitalRead(PIN_SCL));
  if (carrier == REV_F)
    say("rev F lines %s: bus mode %d (1 with the display rail up), data 2 and 3 %d %d, I2C power %d, sensor fault line %d (0 = fault), supply line %d (0 = connected), charge line %d (0 = charging)",
        when, digitalRead(PIN_BS1), digitalRead(PIN_SI2), digitalRead(PIN_SI3), digitalRead(PIN_I2C_PWR), digitalRead(PIN_QT_FAULT),
        digitalRead(PIN_CHG_PG), digitalRead(PIN_CHG_STAT));
}

// ---------------------------------------------------------------- the panel's turn
static Job drawing;
static uint32_t retryAt = 0;
static int drawsFailed = 0;   // in a row

static void tickPanel() {
  if (panelDone) {
    panelDone = false;
    panelBusy = false;
    drawGuard = 0;
    say("panel: %s %s(%s)", drawing.kind == Job::PHOTO ? drawing.id.c_str() : "notice", panelOk ? "drawn " : "FAILED ", panelNote.c_str());
    Held held;
    rotator->drawn(drawing, panelOk);
    if (panelOk) naps.drawn++;
    else naps.notDrawn++;
    if (panelOk) drawsFailed = 0;
    else {
      sayLines("after a draw that failed");
      drawsFailed++;
      retryAt = millis() + 60000;
    }
    return;
  }
  if (panelBusy || (int32_t)(millis() - retryAt) < 0) return;
  Held held;
  Job job = rotator->decide();
  if (job.kind == Job::NONE) return;
  bool ready = false;
  uint32_t began = millis();
  if (job.kind == Job::NOTICE) {
    ready = job.paired ? notice::photos(panelFrame, job.portrait) : notice::pair(panelFrame, store->tag());
  } else {
    size_t n = 0;
    uint32_t t = millis();
    work();
    uint8_t *data = store->read(job.id, n);
    ready = data && photo::frame(data, n, panelFrame);
    if (!ready) {
      if (!data) say("panel: photo %s could not be read from %s (%lu ms)", job.id.c_str(), onCard ? "the card" : "flash", (unsigned long)(millis() - t));
      else if (photo::id(data, n) != job.id) say("panel: photo %s is damaged where it is stored: %u bytes that do not match its name", job.id.c_str(), (unsigned)n);
      else say("panel: photo %s reads back whole but is not a valid photo", job.id.c_str());
    }
    if (data) free(data);
  }
  if (!ready) {
    say("panel: trying %s in a minute", job.kind == Job::PHOTO ? "the next photo" : "again");
    rotator->drawn(job, false);
    if (job.kind == Job::PHOTO) rotator->skip(job.id);
    drawsFailed++;
    retryAt = millis() + 60000;
    return;
  }
  // the marks go where the bottom right corner of what is drawn is: a notice may be upright on a frame that lies
  bool portrait = job.kind == Job::NOTICE ? job.portrait : store->settings.hang == "portrait";
  if (batteryLow) overlay::lowBattery(panelFrame, portrait);
  if (store->settings.batteryText) overlay::batteryText(panelFrame, portrait, batteryPercent, batteryLow);
  work();   // the picture goes to the panel at full speed
  drawing = job;
  panelBusy = true;
  drawGuard = GUARD;
  say("panel: drawing %s (made ready in %lu ms)", job.kind == Job::PHOTO ? job.id.c_str() : (job.paired ? "the add-photos screen" : "the pairing screen"),
      (unsigned long)(millis() - began));
  xTaskNotifyGive(panelTask);
}

// ---------------------------------------------------------------- sleep
// How long the radio stays on. Awake with Bluetooth the board takes roughly a hundred times what it takes
// asleep, so these minutes are what a press costs: three with no phone connected cost about as much as a
// day of hourly photo changes (estimates, not measured).
static const uint32_t AWAKE_FOR = 3 * 60 * 1000;      // after a press or a phone's last word, no phone connected
static const uint32_t AWAKE_LINKED = 10 * 60 * 1000;  // the same with a phone connected and saying nothing
static const uint64_t WAKE_PIN = 1ULL << PIN_SW_A;

// Deep sleep: only the clock and button A's line stay alive. The display rail goes off. On rev E it is
// emptied while the chip sleeps: the two I2C lines, whose pull-ups hang on that rail, are held low through
// the sleep (it took three seconds of staying awake before 0.7.0). On rev F the rail's switch empties it,
// and the switch of the I2C pull-ups and the sensor socket goes off as well. seconds < 0: until button A is
// pressed. The frame starts from the top when it wakes (setup).
static void nap(int64_t seconds) {
  Held held;
  doing("going to sleep");
  if (seconds < 0) say("sleeping until button A is pressed");
  else say("sleeping for %ld s, until the next change; button A wakes it sooner", (long)seconds);
  if (bleServer) {
    BLEDevice::getAdvertising()->stop();
    if (bleServer->getConnectedCount()) {
      bleServer->disconnect(bleServer->getConnId());
      delay(200);
    }
  }
  naps.mark = NAP_MARK;
  strlcpy(naps.onPanel, rotator->onPanel().c_str(), sizeof(naps.onPanel));
  naps.sleptAt = time(nullptr);
  naps.awake += millis() / 1000;
  naps.dozed += dozedMs / 1000;
  if (Serial.isPlugged()) {
    Serial.flush();
    delay(50);
  }
  SPI.end();
  if (wireUp) Wire.end();
  linesLow();
  digitalWrite(PIN_EPD_PWR, LOW);
  if (carrier == REV_F) {
    // the two I2C lines are let go and follow their pull-ups' rail down; the charger's enable line is let go
    // too (it is, but for the moment of a restart of the charge)
    pinMode(PIN_SDA, INPUT);
    pinMode(PIN_SCL, INPUT);
    digitalWrite(PIN_I2C_PWR, LOW);
    pinMode(PIN_CHG_CE, INPUT);
  } else {
    pinMode(PIN_SDA, OUTPUT);
    pinMode(PIN_SCL, OUTPUT);
    digitalWrite(PIN_SDA, LOW);
    digitalWrite(PIN_SCL, LOW);
    gpio_hold_en((gpio_num_t)PIN_SDA);       // low through the sleep: the rail empties through their pull-ups
    gpio_hold_en((gpio_num_t)PIN_SCL);
  }
  // the display rail stays off; pad 42 (rev E's 5 V enable, rev F's I2C switch) has a pull-down of its own on both
  gpio_hold_en((gpio_num_t)PIN_EPD_PWR);
  // the pressed button pulls its line low. As in a start that never dozed: the low-power pin circuits off
  // and the wake line latched as an input (see doze)
  esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_AUTO);
  esp_sleep_enable_ext1_wakeup(WAKE_PIN, ESP_EXT1_WAKEUP_ALL_LOW);
  if (seconds >= 0) esp_sleep_enable_timer_wakeup((uint64_t)seconds * 1000000ULL);
  esp_deep_sleep_start();
}

// Sleeps when there is nothing to do. now = true: the serial command z, which does not wait for the radio's
// time to run out and sleeps with a computer attached.
static void tickSleep(bool now = false) {
  uint32_t ms = millis();
  bool linked = bleServer && bleServer->getConnectedCount() != 0;
  // Somebody is using the frame: the radio's time starts over. A redraw is not that. (It was counted once,
  // and with a change every five minutes the frame then never slept again after one button press.)
  bool used = wifiState != "off" || hotspotWanted || service->pairingOpen();
  used = used || digitalRead(PIN_SW_A) == 0;
  if (used) lastActive = ms;
  if (used || panelBusy || panelDone) {
    if (now) say("not sleeping: the panel, the hotspot, pairing or the button is busy");
    return;
  }
  if (!now) {
    // signed: another task may have set lastActive a moment after ms was read
    if (reachable && (int32_t)(ms - lastActive) < (int32_t)(linked ? AWAKE_LINKED : AWAKE_FOR)) return;
    if (Serial.isPlugged()) {
      if (reachable) radioOff();
      return;
    }
  }
  int64_t seconds = -1;
  {
    Held held;
    int64_t due = rotator->nextChange();
    if (due >= 0) seconds = due - (int64_t)time(nullptr) + 1;
  }
  if ((int32_t)(retryAt - ms) > 0) {
    // a draw that failed is tried again a minute later, awake. After three in a row (a card that has gone,
    // say) the frame sleeps all the same, and tries again in a quarter of an hour.
    if (drawsFailed < 3) {
      if (now) say("not sleeping: a draw that failed is about to be tried again");
      return;
    }
    nap(seconds < 900 ? 900 : seconds);
  }
  if (seconds >= 0 && seconds < 20) {   // too close to be worth it: the loop draws it
    if (now) say("not sleeping: the next change is %ld s away", (long)seconds);
    return;
  }
  nap(seconds);
}

// While the panel redraws, radio off and nobody on USB: nothing to do but wait for BUSY, asleep. Button A
// ends the doze and is then seen by pollButton; the ten seconds are only a limit.
static void tickDoze() {
  if (!panelWaiting || !mayDoze() || button.hold.watching()) return;
  doze(10000, 1);
}

// ---------------------------------------------------------------- start
static void status() {
  Held held;
  int64_t due = rotator->nextChange();
  say("status: frame %s \"%s\", %u photos on %s, %llu KB free, showing %s, %s, next change %s, pairing %s, hotspot %s, battery %s (%+.1f %% an hour), processor %u MHz, Bluetooth %s, woken %u times by the clock and %u by button A, asleep %u s, awake %u s of which dozing %u s, redraws %u and %u that failed, heap %u, PSRAM %u, card commands tried again %u, given up %u",
      store->id.c_str(), store->settings.name.c_str(), (unsigned)store->photos.size(), onCard ? "the card" : "the board's flash",
      (unsigned long long)(roomLeft() / 1024), store->showing.empty() ? "nothing" : store->showing.c_str(), store->settings.paused ? "paused" : "running",
      due < 0 ? "none" : String((long)(due - time(nullptr))).c_str(), service->pairingOpen() ? "open" : "closed", wifiState.c_str(),
      batteryPercent < 0 ? "unknown" : String(batteryPercent).c_str(), batteryRate, (unsigned)getCpuFrequencyMhz(),
      !reachable ? "off" : bleServer->getConnectedCount() ? "on, a phone is connected" : advFast ? "on, advertising quickly" : "on, advertising slowly",
      (unsigned)naps.byClock, (unsigned)naps.byButton, (unsigned)naps.asleep, (unsigned)(naps.awake + millis() / 1000),
      (unsigned)(naps.dozed + dozedMs / 1000), (unsigned)naps.drawn, (unsigned)naps.notDrawn, (unsigned)ESP.getFreeHeap(),
      (unsigned)ESP.getFreePsram(), (unsigned)cardRetries, (unsigned)cardGaveUp);
  // a line of its own: the status line fills what say can print
  say("restarts since the power came on that were neither a sleep nor asked for: %u%s%s", (unsigned)endsUnasked,
      endsUnasked ? "; the last: " : "", endsUnasked ? lastEnd : "");
  if (carrier == REV_F)
    say("rev F: charger %s, charges started afresh %d, I2C and sensor socket power %s, panel setting byte 0x%02X", chargerNow, (int)chargeRestarts,
        socketFault ? "off after a fault" : busOn ? "on" : "off", panelSetting2);
}

// A board that is neither rev E nor rev F: it says so on the USB port for five minutes, then starts again
// and looks once more. Only pad 42 has been driven, and that low.
static void notKnown() {
  doing("on a board it does not know");
  Serial.begin(115200);
  for (int i = 0; i < 60; i++) {
    Serial.printf("inkyFrame %s: this is neither a rev E nor a rev F carrier (pad 40 read low %d times of 9, pad 48 %d of 9). No line that differs between the two is driven. Starting again in %d s.\n",
                  FRAME_VERSION, idLows, id2Lows, (60 - i) * 5);
    delay(5000);
  }
  ESP.restart();
}

void setup() {
  esp_sleep_wakeup_cause_t woke = esp_sleep_get_wakeup_cause();
  uint64_t wokeBy = woke == ESP_SLEEP_WAKEUP_EXT1 ? esp_sleep_get_ext1_wakeup_status() : 0;
  if (naps.mark != NAP_MARK) {   // the power came on
    memset(&naps, 0, sizeof(naps));
    naps.mark = NAP_MARK;
    woke = ESP_SLEEP_WAKEUP_UNDEFINED;
  }
  bool slept = woke == ESP_SLEEP_WAKEUP_TIMER || woke == ESP_SLEEP_WAKEUP_EXT1;
  // what the run before this one was doing, when it ended in anything but a sleep or a loss of power
  char before[sizeof(trail)] = "";
  if (trailMark != TRAIL || esp_reset_reason() == ESP_RST_POWERON) {   // the power came on: nothing is known
    endsUnasked = 0;
    lastEnd[0] = 0;
  } else if (!slept) {
    trail[sizeof(trail) - 1] = 0;
    strlcpy(before, trail, sizeof(before));
    if (strcmp(before, "restarting, as asked") != 0) {
      endsUnasked++;
      snprintf(lastEnd, sizeof(lastEnd), "reset reason %d (%s) after %lu s, %s, while: %s", (int)esp_reset_reason(),
               resetWords((int)esp_reset_reason()), (unsigned long)(trailUpMs / 1000),
               trailRadio == 2 ? "Bluetooth and hotspot on" : trailRadio == 1 ? "Bluetooth on" : "radio off", before);
    }
  }
  lastEnd[sizeof(lastEnd) - 1] = 0;
  trailUpMs = 0;
  trailRadio = 0;
  doing("starting");
  digitalWrite(PIN_42, LOW);   // low on either board, before anything else (see the pin tables)
  pinMode(PIN_42, OUTPUT);
  digitalWrite(PIN_42, LOW);
  carrier = whichBoard();
  if (carrier == NOT_KNOWN) notKnown();   // does not come back
  pinMode(PIN_EPD_PWR, OUTPUT);
  digitalWrite(PIN_EPD_PWR, LOW);
  gpio_hold_dis((gpio_num_t)PIN_EPD_PWR);   // held low through a sleep
  gpio_hold_dis((gpio_num_t)PIN_SDA);       // as were the two I2C lines, to empty the display rail
  gpio_hold_dis((gpio_num_t)PIN_SCL);
  linesLow();
  rtc_gpio_hold_dis((gpio_num_t)PIN_SW_A);   // the sleep had it as its wake line, latched
  rtc_gpio_deinit((gpio_num_t)PIN_SW_A);
  pinMode(PIN_SW_A, INPUT);   // the board's 100 k pull-up holds it high
  // Button A's line is the only wake line, so a wake by a line is button A, whatever the chip's own list of
  // lines says: on 0.7.1 that list came back empty after a press of A (once out of once).
  bool wokeByA = woke == ESP_SLEEP_WAKEUP_EXT1;
  if (wokeByA) {
    wakeHoldWatched = true;
    attachInterrupt(PIN_SW_A, onWakeLetGo, RISING);
    if (digitalRead(PIN_SW_A) != 0 && !wakeLetGo) wakeLetGo = millis() | 1;   // up already
  }
  pinMode(PIN_SD_DETECT, INPUT_PULLUP);
  if (PIN_XIAO_LED >= 0) {
    pinMode(PIN_XIAO_LED, OUTPUT);
    digitalWrite(PIN_XIAO_LED, HIGH);
  }
  if (carrier == REV_F) {
    pinMode(PIN_CHG_PG, INPUT);          // each has a pull-up on the board
    pinMode(PIN_CHG_STAT, INPUT);
    pinMode(PIN_CHG_CE, INPUT);          // the board holds it low: charging allowed
    pinMode(PIN_QT_FAULT, INPUT_PULLUP);   // an open-drain line with no pull-up on the board
  }
  Serial.begin(115200);
  uint32_t t0 = millis();
  // a computer on the USB socket gets up to three seconds to open the port; with none there, no wait
  while (!Serial && millis() - t0 < 3000 && (Serial.isPlugged() || millis() - t0 < 300)) delay(10);
  if (woke == ESP_SLEEP_WAKEUP_TIMER && !Serial.isPlugged()) {
    // woken by the clock to change the photo, nobody listening: at the slow pace from the start (the
    // unpacking of the photo asks for full speed itself)
    setCpuFrequencyMhz(80);
    fastNow = false;
  }
  bool lastDrawDied = drawGuard == GUARD && esp_reset_reason() != ESP_RST_POWERON;
  drawGuard = 0;
  say("inkyFrame %s on the %s carrier, start: reset reason %d%s", FRAME_VERSION, carrierName(), (int)esp_reset_reason(),
      woke == ESP_SLEEP_WAKEUP_TIMER ? ", woken by the clock" : woke == ESP_SLEEP_WAKEUP_EXT1 ? ", woken by button A" : "");
  if (idLows < 0) say("board: %s, as before the sleep (its marks are only read after a power-up, a reset or a flash)", carrierName());
  else say("board: %s (its mark, pad 40, read low %d times of 9%s)", carrierName(), idLows,
           carrier == REV_F ? (String("; pad 48 ") + id2Lows + " of 9").c_str() : "");
#ifdef INKYFRAME_NO_DOZE
  say("a test build: it never goes into a light sleep");
#endif
  if (before[0]) say("the run before this one ended while: %s", before);
  if (endsUnasked) say("restarts that were neither a sleep nor asked for, since the power came on: %u; the last: %s", (unsigned)endsUnasked, lastEnd);

  lock = xSemaphoreCreateRecursiveMutex();
  static StaticMessageBuffer_t inboxState;
  const size_t inboxSize = 96 * 1024;
  inbox = xMessageBufferCreateStatic(inboxSize, (uint8_t *)ps_malloc(inboxSize + 1), &inboxState);
  panelFrame = (uint8_t *)ps_malloc(photo::FRAME_BYTES);
  if (!panelFrame) say("NO PSRAM: this firmware needs the 8 MB of the XIAO ESP32-S3 Plus (rev E) or of the ESP32-S3-WROOM-1U-N16R8 (rev F)");

  doing("start: emptying the display rail");
  say("display rail: %s", powerDisplay(slept) ? "up" : "DID NOT COME UP");
  SPI.begin(PIN_SCK, PIN_MISO, PIN_MOSI, -1);
  driveLines(LINE_DRIVE);
  doing("start: the card");
  startCard();
  driveLines(LINE_DRIVE);   // again: starting the card sets its select pin up afresh
  doing("start: the board's flash file system");
  if (!LittleFS.begin(true)) say("the board's flash file system would not start");
  say("card: %s", cardNote.c_str());
  doing("start: the battery gauge");
  readBattery();   // logs what it finds
  doing("start: reading what is stored");

  store = new Store(board, "/littlefs", onCard ? "/sd/inkyframe" : "/littlefs/photos");
  store->begin();
  rotator = new Rotator(*store, board);
  service = new Service(*store, *rotator, board, "esp32");
  service->begin();

  doing("running");
  xTaskCreatePinnedToCore(panelLoop, "panel", 6144, nullptr, 2, &panelTask, 1);
  if (slept) {
    sayLines("after waking");
    rotator->assumeOnPanel(naps.onPanel);   // the picture is still there: nothing to draw until a change is due
    // only a difference that can be a sleep: the clock jumps when a phone sets it, and reads anything at all
    // after a flash until one has (0.7.2 added four thousand million seconds at one such wake)
    int64_t was = (int64_t)time(nullptr) - naps.sleptAt;
    if (was > 0 && was < 40 * 86400) naps.asleep += (uint32_t)was;
    say("the clock reads %lld; it read %lld when the sleep began", (long long)time(nullptr), (long long)naps.sleptAt);
    if (woke == ESP_SLEEP_WAKEUP_TIMER) naps.byClock++;
    else naps.byButton++;
  }
  if (woke == ESP_SLEEP_WAKEUP_EXT1) {
    // the press that woke the frame wakes it and nothing more, unless it is held on: two seconds for
    // pairing, ten for a reset, counted from the press that woke it
    say("button A (the chip's list of wake lines: %llx; let go %s)", (unsigned long long)wokeBy,
        wakeLetGo ? String((unsigned long)wakeLetGo).c_str() : "not yet");
    reach();
    detachInterrupt(PIN_SW_A);
    wakeHoldWatched = false;
    button.woke = true;
    button.hold.edge(true, 0u - WAKE_LATENCY);
    if (digitalRead(PIN_SW_A) == 0 && !wakeLetGo) button.down = true;   // the hold goes on: pollButton sees it come up
    else button.hold.edge(false, wakeLetGo ? wakeLetGo : millis());
  }
  if (lastDrawDied) {
    say("the last redraw ended in a reset: waiting a minute before drawing again");
    retryAt = millis() + 60000;
  }
  status();
}

void loop() {
  static uint32_t lastBattery = 0, lastStatus = 0;
  trailUpMs = millis();
  trailRadio = wifiState != "off" ? 2 : reachable ? 1 : 0;
  pollButton();
  computerNear();
  tickCharger();
  tickHotspot();
  tickPanel();
  tickAdvertising();
  tickPace();
  tickSleep();
  tickDoze();
  static bool printShown = store->settings.batteryText;
  if (store->settings.batteryText != printShown) {   // the setting was changed: show it, or take it away, now
    printShown = store->settings.batteryText;
    Held held;
    rotator->redraw();
  }
  if (millis() - lastBattery > 60000) {
    lastBattery = millis();
    readBattery();
  }
  if (millis() - lastStatus > 300000) {
    lastStatus = millis();
    status();
  }
  if (PIN_XIAO_LED >= 0) digitalWrite(PIN_XIAO_LED, service->pairingOpen() ? LOW : HIGH);
  while (Serial.available()) {
    int c = Serial.read();
    if (c != 's') work();
    if (c == 's') status();
    else if (c == 'b') reach();       // as a press of button A does: Bluetooth on
    else if (c == 'z') tickSleep(true);   // sleep now, computer or not
    else if (c == 'Z') {                  // sleep for half a minute, to see the clock wake the frame
      if (panelBusy || wifiState != "off") say("not sleeping: the panel or the hotspot is busy");
      else nap(30);
    }
    else if (c == 'd') {                  // doze with a computer attached too (the port goes away meanwhile)
      dozeAttached = !dozeAttached;
      say("dozing with a computer attached: %s", dozeAttached ? "yes" : "no");
    }
    else if (c == 'l') sayLines("asked");
    else if (c == 'm' && carrier == REV_F) {   // see drawPanel
      panelSetting2 = panelSetting2 == 0x69 ? 0x6B : 0x69;
      say("panel: the second byte of its setting is 0x%02X from the next redraw until the next start (0x69 is Seeed's value, 0x6B the Inky's)", panelSetting2);
    }
    else if (c == 'n') {                  // the next photo, as button A on a frame that is awake, but without the radio
      say("next photo, asked over the serial line");
      Held held;
      rotator->step(+1);
    }
    else if (c == 'c') {
      Held held;
      cardProbe("asked");
    }
    else if (c == 'f') {
      Held held;
      cardScan(true);
    }
    else if (c == 'h') {
      handHz = handHz == 4000000 ? 10000000 : handHz == 10000000 ? 20000000 : handHz == 20000000 ? 26000000 : 4000000;
      say("card scan: reads by hand at %lu Hz from now on", (unsigned long)handHz);
    }
    else if (c >= '0' && c <= '3') {
      driveLines(c - '0');
      say("card lines: drive strength %c", c);
    }
    else if (c == 'p') {
      reach();
      Held held;
      service->openPairing();
    } else if (c == 'r') {
      say("restarting");
      doing("restarting, as asked");
      Serial.flush();
      delay(100);
      ESP.restart();
    }
  }
  drainInbox(20);   // rests here, and wakes at once when a phone writes
}
