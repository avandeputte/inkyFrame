// Draws the test picture on a computer: cc -O2 -o preview tools/preview.c && ./preview out.ppm [halves.bin]
// out.ppm is the picture as it should look on the panel; halves.bin is the 960,000 bytes the firmware sends.
#include <stdio.h>
#include "../src/pattern.h"

int main(int argc, char **argv) {
  static const uint8_t RGB[7][3] = {{0, 0, 0}, {255, 255, 255}, {255, 230, 0}, {200, 0, 0}, {0, 0, 0}, {0, 60, 200}, {0, 140, 60}};
  if (argc < 2) return 1;
  FILE *f = fopen(argv[1], "wb");
  fprintf(f, "P6\n%d %d\n255\n", PANEL_W, PANEL_H);
  for (int y = 0; y < PANEL_H; y++)
    for (int x = 0; x < PANEL_W; x++) fwrite(RGB[patternPixel(x, y)], 1, 3, f);
  fclose(f);
  if (argc > 2) {
    uint8_t line[300];
    f = fopen(argv[2], "wb");
    for (int half = 0; half < 2; half++)
      for (int i = 0; i < PANEL_W; i++) {
        packRow(i, half * 600, line);
        fwrite(line, 1, 300, f);
      }
    fclose(f);
  }
  return 0;
}
