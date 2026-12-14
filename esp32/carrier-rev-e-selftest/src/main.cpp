// Self-test for the Inky carrier board, rev E (Seeed XIAO ESP32-S3 Plus).
//
// Runs without the Inky display attached and reports over the XIAO's USB port (115200).
// It checks the module itself, the hand-soldered pads (no two joined), the display power
// switch, the pull-up resistors, the battery gauge, the card slot and the radio.
//
// It never switches the 5 V output on: that output feeds the XIAO's own USB socket, and a
// computer is plugged into it while this runs.
//
// Send "r" to run the tests again (the board restarts and runs them from a clean start). A status line is
// printed every two seconds.

#include <Arduino.h>
#include <SD.h>
#include <SPI.h>
#include <WiFi.h>
#include <Wire.h>
#include "sd_diskio.h"
#include <dirent.h>
#include "driver/gpio.h"

// ---- the rev E pin table (docs: Inky carrier rev E)
const int PIN_SW_C = 1, PIN_SW_D = 2, PIN_SD_DETECT = 3, PIN_BUSY = 4, PIN_SDA = 5, PIN_SCL = 6;
const int PIN_LED = 43, PIN_CS0 = 44, PIN_SCK = 7, PIN_MISO = 8, PIN_MOSI = 9;
const int PIN_DC = 38, PIN_RST = 39, PIN_SPARE = 40, PIN_SD_CS = 41, PIN_5V_EN = 42, PIN_EPD_PWR = 10;
const int PIN_SW_A = 13, PIN_SW_B = 12, PIN_CS1 = 11;
const int PIN_XIAO_LED = 21;   // the XIAO's own small light, on when low

struct Pin {
  int gpio;
  const char *name;
  bool external;   // has a resistor on the board, so no internal pull-up in the pad test
};
// In the order of the pads along the XIAO's two edges, so that neighbours in this list are neighbours on the board.
// GPIO42 (5 V enable) is between SDA and SCL. It is held low throughout and never driven high.
const Pin PADS[] = {
    {PIN_SW_C, "D0 button C", true},  {PIN_DC, "D11 DC", false},      {PIN_SW_D, "D1 button D", true},
    {PIN_RST, "D12 RESET", false},    {PIN_SD_DETECT, "D2 card detect", false}, {PIN_SPARE, "D13 spare", false},
    {PIN_BUSY, "D3 BUSY", true},      {PIN_SD_CS, "D14 card CS", true}, {PIN_SDA, "D4 SDA", true},
    {PIN_SCL, "D5 SCL", true},        {PIN_LED, "D6 Inky light", false},
    {PIN_CS0, "D7 CS0", false},       {PIN_CS1, "D19 CS1", false},    {PIN_SCK, "D8 clock", false},
    {PIN_SW_B, "D18 button B", true}, {PIN_MISO, "D9 card data in", false}, {PIN_SW_A, "D17 button A", true},
    {PIN_MOSI, "D10 data out", false}, {PIN_EPD_PWR, "D16 display power", true},
};
const int NPADS = sizeof(PADS) / sizeof(PADS[0]);

int nPass = 0, nFail = 0, nSkip = 0;

void result(const char *state, const char *name, const String &detail) {
  Serial.printf("TEST %-5s %-28s %s\n", state, name, detail.c_str());
  if (!strcmp(state, "PASS")) nPass++;
  else if (!strcmp(state, "FAIL")) nFail++;
  else if (!strcmp(state, "SKIP")) nSkip++;
}

void hold5vOff() {
  digitalWrite(PIN_5V_EN, LOW);
  pinMode(PIN_5V_EN, OUTPUT);
  digitalWrite(PIN_5V_EN, LOW);
}

void releaseAll() {
  for (int i = 0; i < NPADS; i++) {
    gpio_reset_pin((gpio_num_t)PADS[i].gpio);   // input, pull-up on
    pinMode(PADS[i].gpio, PADS[i].external ? INPUT : INPUT_PULLUP);
    gpio_set_drive_capability((gpio_num_t)PADS[i].gpio, GPIO_DRIVE_CAP_0);
  }
  hold5vOff();
}

// ---------------------------------------------------------------- the module
void testModule() {
  Serial.printf("INFO  chip %s rev %d, %d cores, %d MHz, SDK %s\n", ESP.getChipModel(), ESP.getChipRevision(),
                ESP.getChipCores(), ESP.getCpuFreqMHz(), ESP.getSdkVersion());
  uint32_t flash = ESP.getFlashChipSize();
  result(flash == 16u * 1024 * 1024 ? "PASS" : "FAIL", "flash size", String(flash / (1024 * 1024)) + " MB (expect 16)");
  if (!psramFound()) {
    result("FAIL", "PSRAM", "not found");
    return;
  }
  uint32_t ps = ESP.getPsramSize();
  const size_t n = 4u * 1024 * 1024;
  uint32_t *buf = (uint32_t *)ps_malloc(n);
  bool ok = buf != nullptr;
  if (ok) {
    for (size_t i = 0; i < n / 4; i++) buf[i] = (uint32_t)i * 2654435761u;
    for (size_t i = 0; i < n / 4 && ok; i++) ok = buf[i] == (uint32_t)i * 2654435761u;
    free(buf);
  }
  result(ok && ps > 7u * 1024 * 1024 ? "PASS" : "FAIL", "PSRAM",
         String(ps / (1024.0 * 1024.0), 1) + " MB (expect 8), 4 MB written and read back " + (ok ? "correctly" : "WRONG"));
}

// ---------------------------------------------------------------- hand-soldered pads
// One pad at a time is driven low, then high, weakly (5 mA), while every other pad listens.
// A pad that changes together with the driven one is joined to it.
// The display rail has 440 uF on it and the switch has no discharge path, so after an earlier run the
// rail stays up for a long time, or sits half way if a card drew it down. Four pads hang on that rail
// through pull-ups, and at a half-way voltage they read as noise. Empty it through the two 4.7 k bus
// pull-ups. Returns true if it had to.
bool drainRail() {
  pinMode(PIN_EPD_PWR, OUTPUT);
  digitalWrite(PIN_EPD_PWR, LOW);
  pinMode(PIN_BUSY, INPUT);
  pinMode(PIN_SD_CS, INPUT);
  pinMode(PIN_SDA, OUTPUT);
  pinMode(PIN_SCL, OUTPUT);
  digitalWrite(PIN_SDA, LOW);
  digitalWrite(PIN_SCL, LOW);
  delay(20);
  bool high = digitalRead(PIN_BUSY);
  bool was = high || analogReadMilliVolts(PIN_BUSY) > 150;
  gpio_reset_pin((gpio_num_t)PIN_BUSY);   // back from the analogue reading to an ordinary input
  pinMode(PIN_BUSY, INPUT);
  if (was) {
    // down to the point where BUSY reads low (about a volt), then three more seconds: the two 4.7 k
    // against 440 uF take about one second to lose two thirds of what is left
    uint32_t t = millis();
    while (digitalRead(PIN_BUSY) && millis() - t < 8000) delay(20);
    delay(3000);
  }
  pinMode(PIN_SDA, INPUT);
  pinMode(PIN_SCL, INPUT);
  delay(20);
  return was;
}

const int SWEEPS = 5;
void testPads() {
  releaseAll();
  delay(5);
  // Run the check with the display rail switched ON. Four pads hang on that rail through pull-ups and a
  // card in the slot is fed from it: with the rail up they all sit at a firm 3.3 V. With it off they
  // float at whatever the rail's capacitors still hold, and a card without power holds its lines down.
  pinMode(PIN_EPD_PWR, OUTPUT);
  digitalWrite(PIN_EPD_PWR, HIGH);
  delay(120);
  String stuck, joined, seen;
  // 5 V enable: must read low, with its pull-down and our low output
  bool en = digitalRead(PIN_5V_EN);
  result(en ? "FAIL" : "PASS", "5 V enable held low", en ? "reads HIGH" : "reads low");
  // A card in the slot closes the detect switch to ground. That pad is then not driven high.
  pinMode(PIN_SD_DETECT, INPUT_PULLUP);
  delay(2);
  bool cardIn = digitalRead(PIN_SD_DETECT) == 0;
  static uint8_t follows[NPADS][NPADS];
  uint8_t noLow[NPADS], noHigh[NPADS], raises[NPADS];
  memset(follows, 0, sizeof(follows));
  memset(noLow, 0, sizeof(noLow));
  memset(noHigh, 0, sizeof(noHigh));
  memset(raises, 0, sizeof(raises));
  for (int sweep = 0; sweep < SWEEPS; sweep++) {
    for (int d = 0; d < NPADS; d++) {
      int g = PADS[d].gpio;
      if (g == PIN_SD_DETECT && cardIn) continue;
      uint8_t lo[NPADS], hi[NPADS];
      pinMode(g, OUTPUT);
      gpio_set_drive_capability((gpio_num_t)g, GPIO_DRIVE_CAP_0);
      gpio_set_direction((gpio_num_t)g, GPIO_MODE_INPUT_OUTPUT);
      digitalWrite(g, LOW);
      delayMicroseconds(600);
      for (int j = 0; j < NPADS; j++) lo[j] = digitalRead(PADS[j].gpio);
      digitalWrite(g, HIGH);
      delayMicroseconds(600);
      for (int j = 0; j < NPADS; j++) hi[j] = digitalRead(PADS[j].gpio);
      if (digitalRead(PIN_5V_EN)) raises[d]++;
      if (g == PIN_EPD_PWR) {
        digitalWrite(g, HIGH);   // the rail stays on for the rest of the check
      } else {
        digitalWrite(g, LOW);
        pinMode(g, PADS[d].external ? INPUT : INPUT_PULLUP);
      }
      if (lo[d] != 0) noLow[d]++;
      if (hi[d] != 1) noHigh[d]++;
      for (int j = 0; j < NPADS; j++)
        if (j != d && lo[j] == 0 && hi[j] == 1) follows[d][j]++;
      delayMicroseconds(300);
    }
  }
  for (int d = 0; d < NPADS; d++) {
    if (noLow[d]) stuck += String(PADS[d].name) + " cannot be pulled low; ";
    if (noHigh[d]) stuck += String(PADS[d].name) + " cannot be pulled high (joined to ground or to the 5 V enable pad?); ";
    if (raises[d]) stuck += String(PADS[d].name) + " raises the 5 V enable line; ";
    for (int j = 0; j < NPADS; j++) {
      if (follows[d][j] == SWEEPS) joined += String(PADS[j].name) + " follows " + PADS[d].name + "; ";
      else if (follows[d][j]) seen += String(PADS[j].name) + " followed " + PADS[d].name + " in " + follows[d][j] + " of " + SWEEPS + "; ";
    }
  }
  String okStuck = cardIn ? String("18 of 19 can be driven low and high; card detect is held at ground by the card in the slot, as it should be")
                          : String("all 19 can be driven low and high");
  result(stuck.length() ? "FAIL" : "PASS", "pads: none stuck", stuck.length() ? stuck : okStuck);
  String okJoined = String("no pad follows another in ") + SWEEPS + " sweeps";
  okJoined += " (display rail switched on for the check)";
  result(joined.length() ? "FAIL" : "PASS", "pads: none joined", joined.length() ? joined : okJoined);
  if (seen.length()) result("INFO", "pads: not repeatable", seen);
  releaseAll();
}

// ---------------------------------------------------------------- button pull-ups
void testButtons() {
  const int b[4] = {PIN_SW_A, PIN_SW_B, PIN_SW_C, PIN_SW_D};
  const char *nm = "ABCD";
  String s;
  bool ok = true;
  for (int i = 0; i < 4; i++) {
    pinMode(b[i], OUTPUT);
    digitalWrite(b[i], LOW);
    delayMicroseconds(500);
    pinMode(b[i], INPUT);   // no internal pull: only the board's 100 k can lift it
    delay(2);
    int v = digitalRead(b[i]);
    ok = ok && v == 1;
    s += String(nm[i]) + "=" + (v ? "high" : "LOW") + "  ";
  }
  result(ok ? "PASS" : "FAIL", "button pull-ups R12 to R15", s + "(no display, so no button can be pressed)");
}

// ---------------------------------------------------------------- display power switch
bool railOn = false;
void testDisplaySwitch() {
  const int rail[4] = {PIN_BUSY, PIN_SDA, PIN_SCL, PIN_SD_CS};
  for (int i = 0; i < 4; i++) pinMode(rail[i], INPUT);
  bool drained = drainRail();
  String off;
  int offHigh = 0;
  for (int i = 0; i < 4; i++) {
    int v = digitalRead(rail[i]);
    offHigh += v;
    off += String(v);
  }
  uint32_t t0 = micros();
  digitalWrite(PIN_EPD_PWR, HIGH);
  int32_t rise = -1;
  while (micros() - t0 < 500000) {
    if (digitalRead(PIN_BUSY)) {
      rise = micros() - t0;
      break;
    }
  }
  delay(60);
  String on;
  int onHigh = 0;
  for (int i = 0; i < 4; i++) {
    int v = digitalRead(rail[i]);
    onHigh += v;
    on += String(v);
  }
  railOn = onHigh == 4;
  String d = "BUSY, SDA, SCL, card CS read " + off + " with the switch off and " + on + " with it on";
  if (rise >= 0) d += ", BUSY rose after " + String(rise / 1000.0, 1) + " ms";
  if (drained) d += " (the rail was still charged from an earlier run and was emptied first)";
  result(railOn && offHigh == 0 ? "PASS" : "FAIL", "display switch and pull-ups", d);
}

// ---------------------------------------------------------------- battery gauge (I2C)
uint16_t gaugeRead(uint8_t reg, bool &ok) {
  Wire.beginTransmission(0x36);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0 || Wire.requestFrom(0x36, 2) != 2) {
    ok = false;
    return 0;
  }
  uint16_t v = Wire.read() << 8;
  v |= Wire.read();
  return v;
}

void testI2C() {
  if (!railOn) {
    result("SKIP", "I2C bus and gauge", "the display rail is not up, and the bus pull-ups hang on it");
    return;
  }
  Wire.begin(PIN_SDA, PIN_SCL, 100000);
  Wire.setTimeOut(50);
  String found;
  bool gauge = false;
  for (uint8_t a = 0x08; a < 0x78; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) {
      found += "0x" + String(a, HEX) + " ";
      if (a == 0x36) gauge = true;
    }
  }
  result("INFO", "I2C scan", found.length() ? found : String("nothing answers"));
  if (!gauge) {
    result("FAIL", "battery gauge MAX17048", "no answer at 0x36. The gauge runs from the battery: is one plugged in, or the board's own USB-C?");
  } else {
    bool ok = true;
    uint16_t ver = gaugeRead(0x08, ok), vcell = gaugeRead(0x02, ok), soc = gaugeRead(0x04, ok);
    // The gauge keeps its estimate from the moment it first got power. If that was before the battery
    // went in, the estimate starts from empty. Quick-start (MODE 0x06 = 0x4000) makes it start over
    // from the voltage it sees now.
    Wire.beginTransmission(0x36);
    Wire.write(0x06);
    Wire.write(0x40);
    Wire.write(0x00);
    bool qs = Wire.endTransmission() == 0;
    delay(1000);
    uint16_t vcell2 = gaugeRead(0x02, ok), soc2 = gaugeRead(0x04, ok);
    result(ok && qs ? "PASS" : "FAIL", "battery gauge MAX17048",
           "version 0x" + String(ver, HEX) + ", cell " + String(vcell2 * 78.125e-6, 3) + " V, " + String(soc2 / 256.0, 1) +
               " % after starting its estimate over (it said " + String(soc / 256.0, 1) + " % at " + String(vcell * 78.125e-6, 3) + " V before)");
  }
  Wire.end();
  pinMode(PIN_SDA, INPUT);
  pinMode(PIN_SCL, INPUT);
}

// ---------------------------------------------------------------- card slot
// The card is woken and read sector by sector first, and a file system is mounted only when a FAT volume
// has been seen on it. (The SD library leaves a stale pointer behind when a mount fails, which crashed a
// second run of an earlier version of this test.)
extern "C" unsigned char ff_disk_initialize(unsigned char pdrv);

static uint32_t le32(const uint8_t *p) { return p[0] | (p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint8_t sector[512];

// What kind of volume starts at this sector of the card? Reads, never writes.
String volumeKind(uint8_t pdrv, uint32_t lba) {
  if (!sd_read_raw(pdrv, sector, lba)) return "unreadable";
  if (!memcmp(sector + 3, "EXFAT   ", 8)) return "exFAT";
  if (!memcmp(sector + 3, "NTFS    ", 8)) return "NTFS";
  if (!memcmp(sector + 32, "NXSB", 4)) return "APFS (Mac)";
  bool sig = sector[510] == 0x55 && sector[511] == 0xAA;
  if (sig && !memcmp(sector + 0x52, "FAT32", 5)) return "FAT32";
  if (sig && !memcmp(sector + 0x36, "FAT1", 4)) return "FAT16 or FAT12";
  if (sd_read_raw(pdrv, sector, lba + 2) && sector[0] == 'H' && (sector[1] == '+' || sector[1] == 'X')) return "Mac OS Extended";
  return "nothing this test knows";
}

// What is on the card: partition table and the kind of each volume. Sets fat when a FAT volume is there
// that the firmware's file system can open, readable when the first sector could be read at all.
String describeCard(uint8_t pdrv, bool &fat, bool &readable) {
  fat = false;
  readable = sd_read_raw(pdrv, sector, 0);
  if (!readable) return "its first sector cannot be read";
  if (sector[510] != 0x55 || sector[511] != 0xAA) return "no partition table and no boot record (blank, or never formatted)";
  if (!memcmp(sector + 3, "EXFAT   ", 8) || !memcmp(sector + 3, "NTFS    ", 8) || !memcmp(sector + 0x52, "FAT32", 5) ||
      !memcmp(sector + 0x36, "FAT1", 4)) {
    String k = volumeKind(pdrv, 0);
    fat = k.startsWith("FAT");
    return "no partition table, the volume starts at the first sector: " + k;
  }
  String s;
  uint32_t first[4];
  uint8_t type[4];
  int n = 0;
  if (sector[0x1C2] == 0xEE) {
    s = "GUID partition table (what a Mac makes by default):";
    if (sd_read_raw(pdrv, sector, 2)) {
      for (int i = 0; i < 4; i++) {
        const uint8_t *e = sector + 128 * i;
        bool used = false;
        for (int k = 0; k < 16; k++) used = used || e[k];
        if (used) first[n++] = le32(e + 32);
      }
    }
    for (int i = 0; i < n; i++) s += " partition " + String(i + 1) + " " + volumeKind(pdrv, first[i]) + ";";
  } else {
    s = "MBR partition table:";
    for (int i = 0; i < 4; i++) {
      const uint8_t *e = sector + 0x1BE + 16 * i;
      if (e[4]) {
        type[n] = e[4];
        first[n++] = le32(e + 8);
      }
    }
    for (int i = 0; i < n; i++) {
      String k = volumeKind(pdrv, first[i]);
      fat = fat || k.startsWith("FAT");
      s += " partition " + String(i + 1) + " type 0x" + String(type[i], HEX) + " " + k + ";";
    }
  }
  if (!n) s += " no partitions in it";
  return s;
}

void testCard() {
  pinMode(PIN_SD_DETECT, INPUT_PULLUP);
  delay(2);
  int cd = digitalRead(PIN_SD_DETECT);
  if (!railOn) {
    result("SKIP", "microSD slot", String("card detect reads ") + (cd ? "high" : "low") + "; the slot's supply (display rail) is not up");
    return;
  }
  SPI.begin(PIN_SCK, PIN_MISO, PIN_MOSI, PIN_SD_CS);
  delay(250);   // a card wants its supply steady for a while before the first command
  const char *types[] = {"none", "MMC", "SD", "SDHC", "unknown"};
  uint8_t pdrv = 0xFF;
  sdcard_type_t t = CARD_NONE;
  int tries = 0;
  while (tries < 3) {
    tries++;
    pdrv = sdcard_init(PIN_SD_CS, &SPI, 4000000);
    if (pdrv == 0xFF) break;
    ff_disk_initialize(pdrv);   // wakes the card; no file system involved yet
    t = sdcard_type(pdrv);
    if (t != CARD_NONE) break;
    sdcard_uninit(pdrv);
    pdrv = 0xFF;
    if (cd) break;   // the slot is empty: once is enough
    delay(300);
  }
  if (t == CARD_NONE) {
    if (cd) result("SKIP", "microSD slot", "slot empty (card detect reads high). Put a card in and send r to test the slot.");
    else result("FAIL", "microSD slot", String("card detect says a card is in, but no card answered in ") + tries + " tries");
  } else {
    uint64_t bytes = (uint64_t)sdcard_num_sectors(pdrv) * sdcard_sector_size(pdrv);
    String card = String("the card answers as ") + types[t > 4 ? 4 : t] + ", " + String((uint32_t)(bytes / (1024 * 1024))) + " MB (try " + tries + ")";
    bool fat = false, readable = false;
    String found = describeCard(pdrv, fat, readable);
    if (!readable) {
      result("FAIL", "microSD slot", card + ", but " + found);
    } else if (!fat) {
      result("PASS", "microSD slot", card + " and its sectors read correctly; card detect reads " + (cd ? "high (WRONG)" : "low") + " with the card in");
      result("INFO", "microSD card contents", found + " This test opens FAT32 only, so no files were listed. Nothing was written.");
    } else if (!sdcard_mount(pdrv, "/sd", 5, false)) {
      result("FAIL", "microSD slot", card + "; " + found + " but the FAT volume would not open");
    } else {
      int files = 0;
      DIR *d = opendir("/sd");
      if (d) {
        while (readdir(d)) files++;
        closedir(d);
      }
      sdcard_unmount(pdrv);
      result("PASS", "microSD slot",
             card + "; " + found + " " + files + " entries in the top folder (read only, nothing written); card detect reads " +
                 (cd ? "high (WRONG)" : "low") + " with the card in");
    }
    sdcard_uninit(pdrv);
  }
  SPI.end();
  pinMode(PIN_SD_CS, INPUT);
}

// ---------------------------------------------------------------- radio
void testRadio() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  delay(100);
  int n = WiFi.scanNetworks();
  int best = -200;
  for (int i = 0; i < n; i++) best = max(best, (int)WiFi.RSSI(i));
  WiFi.scanDelete();
  WiFi.mode(WIFI_OFF);
  if (n <= 0) result("FAIL", "radio (Wi-Fi scan)", "no networks heard. Is the antenna plugged into the XIAO?");
  else result(best > -80 ? "PASS" : "FAIL", "radio (Wi-Fi scan)", String(n) + " networks heard, strongest " + best + " dBm (names not printed)");
}

void runAll() {
  nPass = nFail = nSkip = 0;
  Serial.println();
  Serial.println("==== Inky carrier rev E self-test ====");
  Serial.println("INFO  test version 4");
  hold5vOff();
  testModule();
  testPads();
  testButtons();
  testDisplaySwitch();
  testI2C();
  testCard();
  testRadio();
  result("SKIP", "5 V output for a flash drive", "not switched on: it feeds this same USB socket, where the computer is plugged in");
  nSkip--;
  Serial.printf("==== done: %d passed, %d failed, %d skipped, 1 not tested (5 V output) ====\n", nPass, nFail, nSkip);
  // leave the board quiet: display rail off, pads listening
  releaseAll();
  pinMode(PIN_EPD_PWR, OUTPUT);
  digitalWrite(PIN_EPD_PWR, LOW);
}

void setup() {
  hold5vOff();
  pinMode(PIN_XIAO_LED, OUTPUT);
  digitalWrite(PIN_XIAO_LED, LOW);
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 4000) delay(10);
  delay(300);
  runAll();
}

void loop() {
  static uint32_t last = 0;
  if (Serial.available()) {
    int c = Serial.read();
    if (c == 'r' || c == 'R') {
      // start over from a reset, so that every run begins in the same state
      Serial.println("restarting to run the tests again");
      Serial.flush();
      delay(100);
      ESP.restart();
    }
  }
  if (millis() - last >= 2000) {
    last = millis();
    digitalWrite(PIN_XIAO_LED, !digitalRead(PIN_XIAO_LED));
    Serial.printf("STATUS buttons A=%d B=%d C=%d D=%d (1 = not pressed)  card detect=%d  up %lu s  (send r to test again)\n",
                  digitalRead(PIN_SW_A), digitalRead(PIN_SW_B), digitalRead(PIN_SW_C), digitalRead(PIN_SW_D),
                  digitalRead(PIN_SD_DETECT), (unsigned long)(millis() / 1000));
  }
}
