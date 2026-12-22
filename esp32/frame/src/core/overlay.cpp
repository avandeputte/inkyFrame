#include "overlay.h"

namespace overlay {

static const int WHITE = 1, RED = 3;

// one pixel of the picture as it hangs (x across, y down)
static void put(uint8_t *frame, bool portrait, int x, int y, int ink) {
  int lx = x, ly = y;            // the picture as the panel lies, landscape, 1600 by 1200
  if (portrait) {                // upright 1200 by 1600, turned a quarter anticlockwise onto the panel
    lx = y;
    ly = 1199 - x;
  }
  if (lx < 0 || lx >= 1600 || ly < 0 || ly >= 1200) return;
  int row = lx, col = 1199 - ly;   // docs/PROTOCOL.md: pixel c of row r is P[1199 - c][r]
  int half = col < 600 ? 0 : 1;
  col -= 600 * half;
  uint8_t &b = frame[half * 480000 + row * 300 + col / 2];
  if (col % 2 == 0) b = (b & 0x0F) | (ink << 4);
  else b = (b & 0xF0) | ink;
}

static void box(uint8_t *frame, bool portrait, int x0, int y0, int w, int h, int ink) {
  for (int y = y0; y < y0 + h; y++)
    for (int x = x0; x < x0 + w; x++) put(frame, portrait, x, y, ink);
}

void lowBattery(uint8_t *frame, bool portrait) {
  const int width = portrait ? 1200 : 1600, height = portrait ? 1600 : 1200;
  const int patchW = 84, patchH = 46, margin = 20, line = 4;
  int px = width - margin - patchW, py = height - margin - patchH;
  box(frame, portrait, px, py, patchW, patchH, WHITE);
  // the battery: a 56 by 28 outline, its nub on the right and a thin sliver of charge on the left
  int bx = px + 10, by = py + 9, bw = 56, bh = 28;
  box(frame, portrait, bx, by, bw, line, RED);
  box(frame, portrait, bx, by + bh - line, bw, line, RED);
  box(frame, portrait, bx, by, line, bh, RED);
  box(frame, portrait, bx + bw - line, by, line, bh, RED);
  box(frame, portrait, bx + bw, by + 8, 6, bh - 16, RED);
  box(frame, portrait, bx + line + 3, by + line + 3, 8, bh - 2 * line - 6, RED);
}

// digits and the percent sign, five dots wide and seven high, a row a byte
static const uint8_t GLYPHS[11][7] = {
    {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}, {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}, {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F},
    {0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E}, {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}, {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}, {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}, {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E},
    {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}, {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03}};

void batteryText(uint8_t *frame, bool portrait, int percent, bool beside) {
  if (percent < 0) return;
  if (percent > 100) percent = 100;
  int glyphs[4], count = 0;
  if (percent >= 100) glyphs[count++] = 1;
  if (percent >= 10) glyphs[count++] = (percent / 10) % 10;
  glyphs[count++] = percent % 10;
  glyphs[count++] = 10;
  // each dot of a glyph two panel dots square: figures 14 dots high, 2.4 mm on the 13.3 inch panel
  const int BLACK = 0, dot = 2, gap = 2, pad = 4, margin = 20;
  const int width = portrait ? 1200 : 1600, height = portrait ? 1600 : 1200;
  int patchW = count * 5 * dot + (count - 1) * gap + 2 * pad, patchH = 7 * dot + 2 * pad;
  int px = width - margin - patchW - (beside ? 84 + 6 : 0), py = height - margin - patchH;
  box(frame, portrait, px, py, patchW, patchH, WHITE);
  for (int g = 0; g < count; g++)
    for (int row = 0; row < 7; row++)
      for (int col = 0; col < 5; col++)
        if (GLYPHS[glyphs[g]][row] & (0x10 >> col)) box(frame, portrait, px + pad + g * (5 * dot + gap) + col * dot, py + pad + row * dot, dot, dot, BLACK);
}

void bitmap(uint8_t *frame, bool portrait, int x, int y, int wide, int high, const uint8_t *rows, int stride) {
  const int BLACK = 0;
  for (int row = 0; row < high; row++)
    for (int col = 0; col < wide; col++)
      if (rows[row * stride + col / 8] & (0x80 >> (col % 8))) put(frame, portrait, x + col, y + row, BLACK);
}

}  // namespace overlay
