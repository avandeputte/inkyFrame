#include "notice.h"

#include <string.h>

#include "../notices.h"
#include "overlay.h"
#include "photo.h"

namespace notice {

bool pair(uint8_t *frame, const std::string &tag) {
  if (!photo::inflateFrame(NOTICE_PAIR, sizeof(NOTICE_PAIR), frame, false)) return false;
  // the name is put together from pieces, as pi/inkyframe/panel.py does it: "inkyFrame " and then each character
  // of the tag, side by side, the whole in the middle of the 1200 dots
  int glyphs[4], count = 0, wide = NOTICE_NAME_START_WIDE;
  for (char c : tag) {
    const char *at = c ? strchr(NOTICE_NAME_CHARACTERS, c) : nullptr;
    if (!at || count == 4) continue;
    glyphs[count] = (int)(at - NOTICE_NAME_CHARACTERS);
    wide += NOTICE_NAME_WIDE[glyphs[count++]];
  }
  int x = (1200 - wide) / 2;
  overlay::bitmap(frame, true, x, NOTICE_NAME_Y, NOTICE_NAME_START_WIDE, NOTICE_NAME_HIGH, NOTICE_NAME_START, (NOTICE_NAME_START_WIDE + 7) / 8);
  x += NOTICE_NAME_START_WIDE;
  for (int g = 0; g < count; g++) {
    overlay::bitmap(frame, true, x, NOTICE_NAME_Y, NOTICE_NAME_WIDE[glyphs[g]], NOTICE_NAME_HIGH, NOTICE_NAME_GLYPHS[glyphs[g]], NOTICE_NAME_STRIDE);
    x += NOTICE_NAME_WIDE[glyphs[g]];
  }
  return true;
}

bool photos(uint8_t *frame, bool portrait) {
  if (portrait) return photo::inflateFrame(NOTICE_PHOTOS_PORTRAIT, sizeof(NOTICE_PHOTOS_PORTRAIT), frame, false);
  return photo::inflateFrame(NOTICE_PHOTOS_LANDSCAPE, sizeof(NOTICE_PHOTOS_LANDSCAPE), frame, false);
}

}  // namespace notice
