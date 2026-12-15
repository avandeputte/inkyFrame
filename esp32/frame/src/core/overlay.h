// Small marks drawn over the picture on its way to the panel.
#pragma once
#include <stdint.h>

namespace overlay {
// A tiny red battery on a white patch in the bottom right corner of the picture as it hangs
// (portrait: upright, the panel's own top edge on the right). frame is the 960,000 panel bytes.
void lowBattery(uint8_t *frame, bool portrait);
}
