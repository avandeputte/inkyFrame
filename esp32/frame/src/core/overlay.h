// Small marks drawn over the picture on its way to the panel.
#pragma once
#include <stdint.h>

namespace overlay {
// A tiny red battery on a white patch in the bottom right corner of the picture as it hangs
// (portrait: upright, the panel's own top edge on the right). frame is the 960,000 panel bytes.
void lowBattery(uint8_t *frame, bool portrait);

// The battery level in very small print (2.4 mm high), such as 64%, black on a white patch in the same corner; to the
// left of the red battery when that is drawn too (beside).
void batteryText(uint8_t *frame, bool portrait, int percent, bool beside);
}
