// The frame's two plain text screens, for when it has no photo to show.
#pragma once
#include <stdint.h>
#include <string>

namespace notice {
// "Ready to pair" and how, into the 960,000 panel bytes. Always upright, the way the frames are built: a frame
// that nobody has paired has not been told how it hangs. Under the title stands the frame's own name, "inkyFrame "
// and tag (Store::tag), the one it has in the app's list of frames in range.
bool pair(uint8_t *frame, const std::string &tag);

// "No photos yet" and what to do, upright or lying as the frame hangs.
bool photos(uint8_t *frame, bool portrait);
}
