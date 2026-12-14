// Panel and button test for the Inky carrier board, rev E (Seeed XIAO ESP32-S3 Plus), with the
// Inky Impression 13.3 plugged in.
//
// At start it powers the display, draws one test picture (six ink bars with their names, see
// pattern.h) and reports each step over the XIAO's USB port (115200). After that it watches the four
// buttons and prints every press. A status line every two seconds carries the press counts.
//
// Send "p" to draw the picture again (the board restarts first).
//
// It never switches the 5 V output on: that output feeds the XIAO's own USB socket, and a computer is
// plugged into it while this runs.

#include <Arduino.h>
#include <SD.h>
#include <SPI.h>
#include <Wire.h>
#include "sd_diskio.h"
#include "driver/gpio.h"
#include "esp_system.h"
#include "pattern.h"

// ---- the rev E pin table
const int PIN_SW_C = 1, PIN_SW_D = 2, PIN_SD_DETECT = 3, PIN_BUSY = 4, PIN_SDA = 5, PIN_SCL = 6;
const int PIN_LED = 43, PIN_CS0 = 44, PIN_SCK = 7, PIN_MISO = 8, PIN_MOSI = 9;
const int PIN_DC = 38, PIN_RST = 39, PIN_SD_CS = 41, PIN_5V_EN = 42, PIN_EPD_PWR = 10;
const int PIN_SW_A = 13, PIN_SW_B = 12, PIN_CS1 = 11;
const int PIN_XIAO_LED = 21;   // the XIAO's own small light, on when low

extern "C" unsigned char ff_disk_initialize(unsigned char pdrv);

const uint8_t SEL0 = 1, SEL1 = 2, BOTH = 3;

// Kept across a restart (not across a power cut): set while a draw is running, so that a draw which
// ends in a reset is not started again by itself, over and over.
RTC_NOINIT_ATTR uint32_t drawGuard;
const uint32_t GUARD = 0xD7A31E55;

int nPass = 0, nFail = 0;
void result(const char *state, const char *name, const String &detail) {
  Serial.printf("TEST %-5s %-28s %s\n", state, name, detail.c_str());
  if (!strcmp(state, "PASS")) nPass++;
  else if (!strcmp(state, "FAIL")) nFail++;
}

void hold5vOff() {
  digitalWrite(PIN_5V_EN, LOW);
  pinMode(PIN_5V_EN, OUTPUT);
  digitalWrite(PIN_5V_EN, LOW);
}

// ---------------------------------------------------------------- buttons
struct Button {
  int pin;
  char name;
  bool down;
  uint32_t since;
  int presses;
};
Button buttons[4] = {{PIN_SW_A, 'A', false, 0, 0}, {PIN_SW_B, 'B', false, 0, 0}, {PIN_SW_C, 'C', false, 0, 0}, {PIN_SW_D, 'D', false, 0, 0}};
String pressOrder;

// A press pulls the line to ground. It counts once the line has been low for 30 ms.
void pollButtons() {
  uint32_t now = millis();
  for (Button &b : buttons) {
    bool low = digitalRead(b.pin) == 0;
    if (!low) {
      b.down = false;
      b.since = 0;
    } else if (!b.down) {
      if (!b.since) b.since = now ? now : 1;
      else if (now - b.since >= 30) {
        b.down = true;
        b.presses++;
        if (pressOrder.length() < 40) pressOrder += b.name;
        Serial.printf("BUTTON %c pressed (press %d of this button, at %lu.%lu s)\n", b.name, b.presses, (unsigned long)(now / 1000),
                      (unsigned long)(now % 1000 / 100));
      }
    }
  }
}

void wait(uint32_t ms) {
  uint32_t t = millis();
  while (millis() - t < ms) {
    pollButtons();
    delay(2);
  }
}

// ---------------------------------------------------------------- battery gauge
bool wireUp = false, gaugeFound = false;
float cellVolts() {
  if (!wireUp || !gaugeFound) return 0;
  Wire.beginTransmission(0x36);
  Wire.write(0x02);
  if (Wire.endTransmission(false) != 0 || Wire.requestFrom(0x36, 2) != 2) return 0;
  uint16_t v = Wire.read() << 8;
  v |= Wire.read();
  return v * 78.125e-6;
}

// ---------------------------------------------------------------- I2C bus check
// Looks at the two bus lines as plain pins first (do they rest high, can each be pulled low without
// dragging the other along), then asks the two expected addresses and scans. Leaves the bus running.
const char *wireError(uint8_t e) {
  switch (e) {
    case 0: return "answers";
    case 2: return "no answer (address not acknowledged)";
    case 3: return "no answer (data not acknowledged)";
    case 5: return "timeout (a line is held)";
    default: return "bus error";
  }
}

void busCheck(const char *when) {
  if (wireUp) Wire.end();
  wireUp = false;
  pinMode(PIN_SDA, INPUT);
  pinMode(PIN_SCL, INPUT);
  delay(5);
  int sda = digitalRead(PIN_SDA), scl = digitalRead(PIN_SCL);
  // pull SDA low: SCL must stay high
  pinMode(PIN_SDA, OUTPUT_OPEN_DRAIN);
  digitalWrite(PIN_SDA, LOW);
  delay(2);
  int sdaLow = digitalRead(PIN_SDA), sclWhile = digitalRead(PIN_SCL);
  pinMode(PIN_SDA, INPUT);
  delay(2);
  int sdaBack = digitalRead(PIN_SDA);
  // pull SCL low: SDA must stay high
  pinMode(PIN_SCL, OUTPUT_OPEN_DRAIN);
  digitalWrite(PIN_SCL, LOW);
  delay(2);
  int sclLow = digitalRead(PIN_SCL), sdaWhile = digitalRead(PIN_SDA);
  pinMode(PIN_SCL, INPUT);
  delay(2);
  int sclBack = digitalRead(PIN_SCL);
  // the voltages last, then both pins back from analogue use to ordinary inputs before the bus starts
  int mvSda = analogReadMilliVolts(PIN_SDA), mvScl = analogReadMilliVolts(PIN_SCL);
  gpio_reset_pin((gpio_num_t)PIN_SDA);
  gpio_reset_pin((gpio_num_t)PIN_SCL);
  pinMode(PIN_SDA, INPUT);
  pinMode(PIN_SCL, INPUT);
  delay(2);
  bool linesOk = sda && scl && sdaBack && sclBack && sclWhile && sdaWhile;
  String d = String(when) + ": at rest SDA=" + sda + " (" + mvSda + " mV) SCL=" + scl + " (" + mvScl + " mV); SDA pulled low reads " + sdaLow +
             " and SCL then reads " + sclWhile + "; SCL pulled low reads " + sclLow + " and SDA then reads " + sdaWhile + "; released, SDA=" +
             sdaBack + " SCL=" + sclBack;
  result(linesOk ? "PASS" : "FAIL", "I2C lines", d);

  bool began = Wire.begin(PIN_SDA, PIN_SCL, 100000);
  Wire.setTimeOut(50);
  wireUp = true;
  Wire.beginTransmission(0x36);
  uint8_t eGauge = Wire.endTransmission();
  Wire.beginTransmission(0x50);
  uint8_t eInky = Wire.endTransmission();
  String found;
  for (uint8_t a = 0x08; a < 0x78; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) found += "0x" + String(a, HEX) + " ";
  }
  gaugeFound = eGauge == 0;
  String b = String(when) + ": bus start " + (began ? "ok" : "FAILED") + "; gauge 0x36 " + wireError(eGauge) + " (code " + eGauge +
             "); Inky ID memory 0x50 " + wireError(eInky) + " (code " + eInky + "); scan finds: " + (found.length() ? found : String("nothing"));
  result(gaugeFound ? "PASS" : "FAIL", "I2C bus", b);
  if (gaugeFound) {
    float v = cellVolts();
    result("INFO", "battery", String(v, 3) + " V");
  }
}

// ---------------------------------------------------------------- display power
// With the display's supply off, every line to it is held low, so that nothing feeds it through a signal.
void linesLow() {
  const int p[] = {PIN_CS0, PIN_CS1, PIN_DC, PIN_RST, PIN_SCK, PIN_MOSI, PIN_SD_CS, PIN_LED};
  for (int pin : p) {
    pinMode(pin, OUTPUT);
    digitalWrite(pin, LOW);
  }
  pinMode(PIN_MISO, INPUT);
  pinMode(PIN_BUSY, INPUT);
}

// Switch the display rail off and empty it (it has 440 uF and no discharge path), then switch it on.
// Returns how long the rail took to come up as seen on BUSY's pull-up, in ms, or -1.
float powerCycleDisplay() {
  linesLow();
  pinMode(PIN_EPD_PWR, OUTPUT);
  digitalWrite(PIN_EPD_PWR, LOW);
  pinMode(PIN_SDA, OUTPUT);
  pinMode(PIN_SCL, OUTPUT);
  digitalWrite(PIN_SDA, LOW);
  digitalWrite(PIN_SCL, LOW);
  uint32_t t = millis();
  while (digitalRead(PIN_BUSY) && millis() - t < 8000) wait(20);
  wait(3000);
  pinMode(PIN_SDA, INPUT);
  pinMode(PIN_SCL, INPUT);
  uint32_t t0 = micros();
  digitalWrite(PIN_EPD_PWR, HIGH);
  float rise = -1;
  while (micros() - t0 < 500000) {
    if (digitalRead(PIN_SDA)) {   // SDA has a 4.7 k pull-up to the display rail and nothing drives it now
      rise = (micros() - t0) / 1000.0;
      break;
    }
  }
  wait(200);
  digitalWrite(PIN_SD_CS, HIGH);
  digitalWrite(PIN_CS0, HIGH);
  digitalWrite(PIN_CS1, HIGH);
  digitalWrite(PIN_RST, HIGH);
  wait(50);
  return rise;
}

void displayOff() {
  linesLow();
  digitalWrite(PIN_EPD_PWR, LOW);
}

// ---------------------------------------------------------------- the panel (EL133UF1, two controllers)
void select(uint8_t sel) {
  if (sel & SEL0) digitalWrite(PIN_CS0, LOW);
  if (sel & SEL1) digitalWrite(PIN_CS1, LOW);
}
void deselect() {
  digitalWrite(PIN_CS0, HIGH);
  digitalWrite(PIN_CS1, HIGH);
}

void command(uint8_t c, uint8_t sel, const uint8_t *data = nullptr, size_t n = 0) {
  select(sel);
  digitalWrite(PIN_DC, LOW);
  SPI.transfer(c);
  if (n) {
    digitalWrite(PIN_DC, HIGH);
    SPI.writeBytes(data, n);
  }
  deselect();
  digitalWrite(PIN_DC, LOW);
}
#define CMD(c, sel, ...)                      \
  do {                                        \
    const uint8_t d_[] = {__VA_ARGS__};       \
    command(c, sel, d_, sizeof(d_));          \
  } while (0)

// BUSY is low while the panel is busy. Waits for it to go high; returns the wait in ms, or -1 on timeout.
long busyWait(uint32_t timeoutMs) {
  uint32_t t = millis();
  while (digitalRead(PIN_BUSY) == 0) {
    if (millis() - t > timeoutMs) return -1;
    pollButtons();
    delay(2);
  }
  return millis() - t;
}

void sendHalf(uint8_t sel, int jBase) {
  static uint8_t line[300];
  select(sel);
  digitalWrite(PIN_DC, LOW);
  SPI.transfer(0x10);
  digitalWrite(PIN_DC, HIGH);
  for (int i = 0; i < PANEL_W; i++) {
    packRow(i, jBase, line);
    SPI.writeBytes(line, sizeof(line));
    if ((i & 31) == 0) {
      pollButtons();
      delay(1);   // let the rest of the system breathe
    }
  }
  deselect();
  digitalWrite(PIN_DC, LOW);
}

// The sequence of Pimoroni's inky_el133uf1.py: reset, settings, picture to both controllers, power on,
// refresh, power off.
void drawPicture() {
  String steps;
  bool ok = true;
  float vBefore = cellVolts();
  digitalWrite(PIN_LED, HIGH);
  SPI.beginTransaction(SPISettings(10000000, MSBFIRST, SPI_MODE0));

  digitalWrite(PIN_RST, LOW);
  wait(30);
  digitalWrite(PIN_RST, HIGH);
  wait(300);
  int busyIdle = digitalRead(PIN_BUSY);
  long w = busyWait(1000);
  if (w < 0) {
    ok = false;
    steps += "BUSY stays low after reset (the panel does not come ready); ";
  }

  CMD(0x74, SEL0, 0x00, 0x0C, 0x0C, 0xD9, 0xDD, 0xDD, 0x15, 0x15, 0x55);
  CMD(0xF0, BOTH, 0x49, 0x55, 0x13, 0x5D, 0x05, 0x10);
  CMD(0x00, BOTH, 0xDF, 0x6B);
  CMD(0xA5, SEL0, 0x44, 0x54, 0x00);
  CMD(0x30, BOTH, 0x08);
  CMD(0x50, BOTH, 0x37);   // white border
  CMD(0x60, BOTH, 0x03, 0x03);
  CMD(0x03, SEL0, 0x00, 0xC0, 0x03, 0xA8);
  CMD(0x03, SEL1, 0x00, 0xC0, 0x03, 0x9A);
  CMD(0x86, BOTH, 0x10);
  CMD(0xE3, BOTH, 0x22);
  CMD(0xE0, BOTH, 0x01);
  CMD(0x61, BOTH, 0x04, 0xB0, 0x03, 0x20);
  CMD(0xA4, SEL0, 0x03, 0x00, 0x01, 0x03, 0x00, 0x03, 0x00, 0x00, 0x00);
  CMD(0x01, SEL0, 0x0F, 0x00, 0x28, 0x2C, 0x28, 0x38);
  CMD(0xB6, SEL0, 0x07);
  CMD(0x06, SEL0, 0xE0, 0x20);
  CMD(0xB7, SEL0, 0x01);
  CMD(0x05, SEL0, 0xE0, 0x20);
  CMD(0xB0, SEL0, 0x01);
  CMD(0xB1, SEL0, 0x02);

  uint32_t t0 = millis();
  sendHalf(SEL0, 0);
  sendHalf(SEL1, 600);
  uint32_t sendMs = millis() - t0;

  command(0x04, BOTH);   // power on
  wait(5);
  long pon = busyWait(2000);
  if (pon < 0) {
    ok = false;
    steps += "BUSY stays low after power-on; ";
  }

  CMD(0x12, BOTH, 0x00);   // refresh
  // BUSY drops while the panel redraws and comes back when it is done.
  uint32_t t1 = millis();
  long fell = -1;
  while (millis() - t1 < 5000) {
    if (digitalRead(PIN_BUSY) == 0) {
      fell = millis() - t1;
      break;
    }
    pollButtons();
    delay(1);
  }
  float vMin = vBefore;
  long refresh = -1;
  if (fell < 0) {
    ok = false;
    steps += "BUSY never went low after the refresh command (the panel did not start to redraw, or BUSY does not reach the XIAO); ";
    wait(45000);   // in case it is redrawing after all: never cut it off in the middle
  } else {
    uint32_t lastV = 0;
    while (millis() - t1 < 70000) {
      if (digitalRead(PIN_BUSY)) {
        refresh = millis() - t1;
        break;
      }
      if (millis() - lastV >= 250) {
        lastV = millis();
        float v = cellVolts();
        if (v > 0 && (vMin == 0 || v < vMin)) vMin = v;
      }
      pollButtons();
      delay(2);
    }
    if (refresh < 0) {
      ok = false;
      steps += "BUSY still low 70 s after the refresh command; ";
    }
  }

  if (refresh >= 0 || fell < 0) {   // never power off in the middle of a refresh
    CMD(0x02, BOTH, 0x00);
    wait(5);
    if (busyWait(2000) < 0) {
      ok = false;
      steps += "BUSY stays low after power-off; ";
    }
  }
  SPI.endTransaction();
  digitalWrite(PIN_LED, LOW);

  String d = String("BUSY reads ") + (busyIdle ? "high" : "low") + " after reset; picture sent in " + String(sendMs / 1000.0, 1) + " s; ";
  if (fell >= 0) d += "BUSY went low " + String(fell) + " ms after the refresh command; ";
  if (refresh >= 0) d += "the redraw took " + String(refresh / 1000.0, 1) + " s; ";
  if (vBefore > 0) d += "battery " + String(vBefore, 3) + " V before, lowest " + String(vMin, 3) + " V while redrawing; ";
  result(ok ? "PASS" : "FAIL", "panel redraw", ok ? d + "the panel answered at every step. Now look at the picture." : steps + d);
}

// ---------------------------------------------------------------- start
const char *resetName(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON: return "power on";
    case ESP_RST_SW: return "restart asked for";
    case ESP_RST_PANIC: return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_BROWNOUT: return "BROWNOUT (supply dipped)";
    case ESP_RST_DEEPSLEEP: return "wake from sleep";
    default: return "other (USB or reset button)";
  }
}

void setup() {
  hold5vOff();
  pinMode(PIN_EPD_PWR, OUTPUT);
  digitalWrite(PIN_EPD_PWR, LOW);
  linesLow();
  for (Button &b : buttons) pinMode(b.pin, INPUT);   // the board's 100 k pull-ups hold them high
  pinMode(PIN_SD_DETECT, INPUT_PULLUP);
  pinMode(PIN_XIAO_LED, OUTPUT);
  digitalWrite(PIN_XIAO_LED, LOW);
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 4000) delay(10);
  delay(300);

  esp_reset_reason_t why = esp_reset_reason();
  bool lastDrawDied = drawGuard == GUARD && why != ESP_RST_POWERON;
  Serial.println();
  Serial.println("==== Inky carrier rev E panel test ====");
  Serial.println("INFO  panel test version 2");
  Serial.printf("INFO  this start: %s\n", resetName(why));

  float rise = powerCycleDisplay();
  String power = "the rail did not come up with the display plugged in";
  if (rise >= 0) power = "rail emptied, then up in " + String(rise, 1) + " ms with the display on it";
  result(rise >= 0 ? "PASS" : "FAIL", "display power", power);

  // I2C: the battery gauge (0x36) and, through the header, the Inky's ID memory (0x50)
  busCheck("before the redraw");

  // A card in the slot shares the clock and data lines with the display. Until it has been told to use
  // SPI it listens to every clock edge, so it is woken into SPI mode first; after that it ignores the
  // bus while its own select line is high.
  SPI.begin(PIN_SCK, PIN_MISO, PIN_MOSI, -1);
  if (digitalRead(PIN_SD_DETECT) == 0) {
    uint8_t pdrv = sdcard_init(PIN_SD_CS, &SPI, 4000000);
    if (pdrv != 0xFF) {
      ff_disk_initialize(pdrv);
      sdcard_type_t t = sdcard_type(pdrv);
      result("INFO", "microSD card", t != CARD_NONE ? "in the slot; put into SPI mode so that it stays off the shared lines" : "in the slot but it did not answer");
      sdcard_uninit(pdrv);
    }
    pinMode(PIN_SD_CS, OUTPUT);
    digitalWrite(PIN_SD_CS, HIGH);
  } else {
    result("INFO", "microSD card", "slot empty");
  }

  if (lastDrawDied) {
    result("FAIL", "panel redraw", String("the last try ended in a reset (") + resetName(why) + "). Not drawing again by itself; send p to try once more.");
    drawGuard = 0;
  } else {
    drawGuard = GUARD;
    drawPicture();
    drawGuard = 0;
  }
  busCheck("after the redraw, display still powered");
  Wire.end();
  wireUp = false;
  pinMode(PIN_SDA, INPUT);
  pinMode(PIN_SCL, INPUT);
  displayOff();   // the picture stays on the panel without power
  Serial.printf("==== done: %d passed, %d failed. Buttons: press A, B, C and D once each; every press is printed. ====\n", nPass, nFail);
}

void loop() {
  static uint32_t last = 0;
  pollButtons();
  if (Serial.available()) {
    int c = Serial.read();
    if (c == 'p' || c == 'P') {
      Serial.println("restarting to draw the picture again");
      Serial.flush();
      drawGuard = 0;
      delay(100);
      ESP.restart();
    }
  }
  if (millis() - last >= 2000) {
    last = millis();
    digitalWrite(PIN_XIAO_LED, !digitalRead(PIN_XIAO_LED));
    Serial.printf("STATUS presses A=%d B=%d C=%d D=%d order=%s  held now: %s%s%s%s  up %lu s  (p = draw again)\n", buttons[0].presses,
                  buttons[1].presses, buttons[2].presses, buttons[3].presses, pressOrder.length() ? pressOrder.c_str() : "-",
                  digitalRead(PIN_SW_A) ? "" : "A", digitalRead(PIN_SW_B) ? "" : "B", digitalRead(PIN_SW_C) ? "" : "C",
                  digitalRead(PIN_SW_D) ? "" : "D", (unsigned long)(millis() / 1000));
  }
  delay(2);
}
