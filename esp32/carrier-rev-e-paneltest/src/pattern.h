// Test picture for the Inky Impression 13.3 (1600 x 1200, six inks), drawn pixel by pixel so that no
// frame buffer is needed. Coordinates are the panel as Pimoroni's library sees it: landscape, x to the
// right, y down. Plain C, so that tools/preview.c can draw the same picture on a computer.
#pragma once
#include <stdint.h>
#include <string.h>

enum { INK_BLACK = 0, INK_WHITE = 1, INK_YELLOW = 2, INK_RED = 3, INK_BLUE = 5, INK_GREEN = 6 };
#define PANEL_W 1600
#define PANEL_H 1200
#define HALF_BYTES 480000   // what each of the panel's two controllers takes

// 5 x 7 letters: digits, then A to Z. One byte per column, bit 0 is the top row.
static const uint8_t FONT5X7[36][5] = {
    {0x3E, 0x51, 0x49, 0x45, 0x3E}, {0x00, 0x42, 0x7F, 0x40, 0x00}, {0x42, 0x61, 0x51, 0x49, 0x46}, {0x21, 0x41, 0x45, 0x4B, 0x31},
    {0x18, 0x14, 0x12, 0x7F, 0x10}, {0x27, 0x45, 0x45, 0x45, 0x39}, {0x3C, 0x4A, 0x49, 0x49, 0x30}, {0x01, 0x71, 0x09, 0x05, 0x03},
    {0x36, 0x49, 0x49, 0x49, 0x36}, {0x06, 0x49, 0x49, 0x29, 0x1E},
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, {0x7F, 0x49, 0x49, 0x49, 0x36}, {0x3E, 0x41, 0x41, 0x41, 0x22}, {0x7F, 0x41, 0x41, 0x22, 0x1C},
    {0x7F, 0x49, 0x49, 0x49, 0x41}, {0x7F, 0x09, 0x09, 0x09, 0x01}, {0x3E, 0x41, 0x49, 0x49, 0x7A}, {0x7F, 0x08, 0x08, 0x08, 0x7F},
    {0x00, 0x41, 0x7F, 0x41, 0x00}, {0x20, 0x40, 0x41, 0x3F, 0x01}, {0x7F, 0x08, 0x14, 0x22, 0x41}, {0x7F, 0x40, 0x40, 0x40, 0x40},
    {0x7F, 0x02, 0x0C, 0x02, 0x7F}, {0x7F, 0x04, 0x08, 0x10, 0x7F}, {0x3E, 0x41, 0x41, 0x41, 0x3E}, {0x7F, 0x09, 0x09, 0x09, 0x06},
    {0x3E, 0x41, 0x51, 0x21, 0x5E}, {0x7F, 0x09, 0x19, 0x29, 0x46}, {0x46, 0x49, 0x49, 0x49, 0x31}, {0x01, 0x01, 0x7F, 0x01, 0x01},
    {0x3F, 0x40, 0x40, 0x40, 0x3F}, {0x1F, 0x20, 0x40, 0x20, 0x1F}, {0x3F, 0x40, 0x38, 0x40, 0x3F}, {0x63, 0x14, 0x08, 0x14, 0x63},
    {0x07, 0x08, 0x70, 0x08, 0x07}, {0x61, 0x51, 0x49, 0x45, 0x43},
};

static inline int glyphOn(char c, int gx, int gy) {
  int i;
  if (c >= '0' && c <= '9') i = c - '0';
  else if (c >= 'A' && c <= 'Z') i = 10 + c - 'A';
  else return 0;
  return (FONT5X7[i][gx] >> gy) & 1;
}

static inline int textWidth(const char *s, int scale) { return (int)strlen(s) * 6 * scale - scale; }

// Is (x, y) ink of the text s whose top left corner is (x0, y0)? Letters are 5 x 7 cells of scale pixels.
static inline int textOn(const char *s, int scale, int x0, int y0, int x, int y) {
  if (y < y0 || y >= y0 + 7 * scale || x < x0) return 0;
  int cx = (x - x0) / (6 * scale);
  if (cx >= (int)strlen(s)) return 0;
  int gx = ((x - x0) % (6 * scale)) / scale;
  if (gx >= 5) return 0;
  return glyphOn(s[cx], gx, (y - y0) / scale);
}

// The picture: a black frame, six ink bars with their names across the top half, the same six in the
// opposite order across the bottom half, a title between them, and a tag in two corners.
static inline uint8_t patternPixel(int x, int y) {
  static const uint8_t ORDER[6] = {INK_BLACK, INK_WHITE, INK_YELLOW, INK_RED, INK_BLUE, INK_GREEN};
  static const char *const NAME[6] = {"BLACK", "WHITE", "YELLOW", "RED", "BLUE", "GREEN"};
  const int F = 12;   // frame
  if (x < F || x >= PANEL_W - F || y < F || y >= PANEL_H - F) return INK_BLACK;
  // corner tags: white boxes with a black edge
  if (x < 360 && y < 110) {
    if (x >= 352 || y >= 102) return INK_BLACK;
    return textOn("TOP LEFT", 6, 40, 36, x, y) ? INK_BLACK : INK_WHITE;
  }
  if (x >= PANEL_W - 500 && y >= PANEL_H - 110) {
    if (x < PANEL_W - 492 || y < PANEL_H - 102) return INK_BLACK;
    return textOn("BOTTOM RIGHT", 6, PANEL_W - 468, PANEL_H - 78, x, y) ? INK_BLACK : INK_WHITE;
  }
  // title band
  if (y >= 540 && y < 660) {
    if (y < 546 || y >= 654) return INK_BLACK;
    const char *t = "INKY CARRIER REV E";
    return textOn(t, 10, (PANEL_W - textWidth(t, 10)) / 2, 565, x, y) ? INK_BLACK : INK_WHITE;
  }
  int bar = (x - F) * 6 / (PANEL_W - 2 * F);
  int left = F + bar * (PANEL_W - 2 * F) / 6, width = (PANEL_W - 2 * F) / 6;
  int top = y < 540;
  int k = top ? bar : 5 - bar;
  uint8_t ink = ORDER[k];
  uint8_t pen = (ink == INK_WHITE || ink == INK_YELLOW) ? INK_BLACK : INK_WHITE;
  int ty = top ? 270 : 880;
  if (textOn(NAME[k], 6, left + (width - textWidth(NAME[k], 6)) / 2, ty, x, y)) return pen;
  return ink;
}

// One row of one controller's data, as the panel wants it. The panel is the picture turned a quarter
// turn clockwise: its row i is the picture's column x = i, and its column j is the picture's row
// y = 1199 - j. The first controller takes columns 0 to 599 (the picture's lower half), the second 600
// to 1199. Two pixels to a byte, the first in the high half. 300 bytes per row, 1600 rows.
static inline void packRow(int i, int jBase, uint8_t *line) {
  for (int k = 0; k < 300; k++) {
    int j = jBase + 2 * k;
    line[k] = (uint8_t)((patternPixel(i, PANEL_H - 1 - j) << 4) | patternPixel(i, PANEL_H - 2 - j));
  }
}
