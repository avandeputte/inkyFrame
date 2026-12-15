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

}  // namespace overlay
