// Self-test for the Inky carrier board, rev E (Seeed XIAO ESP32-S3 Plus).
//
// Runs without the Inky display attached and reports over the XIAO's USB port (115200).
// It checks the module itself, the hand-soldered pads (no two joined), the display power
// switch, the pull-up resistors, the battery gauge, the card slot and the radio.
//
// It never switches the 5 V output on: that output feeds the XIAO's own USB socket, and a
// computer is plugged into it while this runs.
//
// Send "r" to run the tests again. A status line is printed every two seconds.

#include <Arduino.h>
#include <SD.h>
#include <SPI.h>
#include <WiFi.h>
#include <Wire.h>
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
void testPads() {
  releaseAll();
  delay(5);
  String stuck, joined;
  // 5 V enable: must read low, with its pull-down and our low output
  bool en = digitalRead(PIN_5V_EN);
  result(en ? "FAIL" : "PASS", "5 V enable held low", en ? "reads HIGH" : "reads low");
  for (int d = 0; d < NPADS; d++) {
    int g = PADS[d].gpio;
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
    bool en2 = digitalRead(PIN_5V_EN);
    digitalWrite(g, LOW);
    pinMode(g, PADS[d].external ? INPUT : INPUT_PULLUP);
    if (lo[d] != 0) stuck += String(PADS[d].name) + " cannot be pulled low; ";
    if (hi[d] != 1) stuck += String(PADS[d].name) + " cannot be pulled high (joined to ground or to the 5 V enable pad?); ";
    if (en2) stuck += String(PADS[d].name) + " raises the 5 V enable line; ";
    for (int j = 0; j < NPADS; j++)
      if (j != d && lo[j] == 0 && hi[j] == 1) joined += String(PADS[d].name) + " + " + PADS[j].name + "; ";
    delayMicroseconds(300);
  }
  result(stuck.length() ? "FAIL" : "PASS", "pads: none stuck", stuck.length() ? stuck : String("all 19 can be driven low and high"));
  result(joined.length() ? "FAIL" : "PASS", "pads: none joined", joined.length() ? joined : String("no pad follows another"));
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
    int mv = analogReadMilliVolts(b[i]);
    pinMode(b[i], INPUT);
    ok = ok && v == 1;
    s += String(nm[i]) + "=" + (v ? "high" : "LOW") + " " + mv + " mV  ";
  }
  result(ok ? "PASS" : "FAIL", "button pull-ups R12 to R15", s + "(no display, so no button can be pressed)");
}

// ---------------------------------------------------------------- display power switch
bool railOn = false;
void testDisplaySwitch() {
  const int rail[4] = {PIN_BUSY, PIN_SDA, PIN_SCL, PIN_SD_CS};
  for (int i = 0; i < 4; i++) pinMode(rail[i], INPUT);
  pinMode(PIN_EPD_PWR, OUTPUT);
  digitalWrite(PIN_EPD_PWR, LOW);
  delay(20);
  // After an earlier run the rail's 440 uF still hold it up (the switch has no discharge path).
  // Empty them through the two 4.7 k bus pull-ups, so that "off" can be seen to be off.
  bool drained = false;
  if (digitalRead(PIN_BUSY)) {
    drained = true;
    pinMode(PIN_SDA, OUTPUT);
    pinMode(PIN_SCL, OUTPUT);
    digitalWrite(PIN_SDA, LOW);
    digitalWrite(PIN_SCL, LOW);
    uint32_t t = millis();
    while (digitalRead(PIN_BUSY) && millis() - t < 8000) delay(20);
    delay(1500);
    pinMode(PIN_SDA, INPUT);
    pinMode(PIN_SCL, INPUT);
    delay(20);
  }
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
    result(ok ? "PASS" : "FAIL", "battery gauge MAX17048",
           "version 0x" + String(ver, HEX) + ", cell " + String(vcell * 78.125e-6, 3) + " V, " + String(soc / 256.0, 1) + " %");
  }
  Wire.end();
  pinMode(PIN_SDA, INPUT);
  pinMode(PIN_SCL, INPUT);
}

// ---------------------------------------------------------------- card slot
void testCard() {
  pinMode(PIN_SD_DETECT, INPUT_PULLUP);
  delay(2);
  int cd = digitalRead(PIN_SD_DETECT);
  if (!railOn) {
    result("SKIP", "microSD card", String("card detect reads ") + (cd ? "high" : "low") + "; the slot's supply (display rail) is not up");
    return;
  }
  SPI.begin(PIN_SCK, PIN_MISO, PIN_MOSI, PIN_SD_CS);
  bool ok = SD.begin(PIN_SD_CS, SPI, 4000000);
  if (!ok) {
    result("SKIP", "microSD card",
           String("no card answered; card detect reads ") + (cd ? "high" : "low") + ". Put a FAT32 card in and send r to test the slot.");
  } else {
    const char *types[] = {"none", "MMC", "SD", "SDHC", "unknown"};
    uint8_t t = SD.cardType();
    int files = 0;
    File root = SD.open("/");
    if (root) {
      while (File f = root.openNextFile()) {
        files++;
        f.close();
      }
      root.close();
    }
    result("PASS", "microSD card",
           String(types[t > 4 ? 4 : t]) + ", " + String((uint32_t)(SD.cardSize() / (1024 * 1024))) + " MB, " + files +
               " entries in the top folder (read only, nothing written); card detect reads " + (cd ? "high" : "low") + " with the card in");
    SD.end();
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
    if (c == 'r' || c == 'R') runAll();
  }
  if (millis() - last >= 2000) {
    last = millis();
    digitalWrite(PIN_XIAO_LED, !digitalRead(PIN_XIAO_LED));
    Serial.printf("STATUS buttons A=%d B=%d C=%d D=%d (1 = not pressed)  card detect=%d  up %lu s  (send r to test again)\n",
                  digitalRead(PIN_SW_A), digitalRead(PIN_SW_B), digitalRead(PIN_SW_C), digitalRead(PIN_SW_D),
                  digitalRead(PIN_SD_DETECT), (unsigned long)(millis() / 1000));
  }
}
