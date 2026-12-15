// The photo file (.ifp) of docs/PROTOCOL.md: check it and inflate its frame.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string>

namespace photo {
const uint32_t WIDTH = 1600, HEIGHT = 1200;
const size_t FRAME_BYTES = 960000;
const size_t THUMB_MAX = 16384;
const size_t FILE_MAX = 2 * 1024 * 1024;

struct Parts {
  const uint8_t *thumb = nullptr;
  size_t thumbLen = 0;
  const uint8_t *deflated = nullptr;
  size_t deflatedLen = 0;
};

// The header checked and the two parts found. False when it is not a photo file.
bool split(const uint8_t *data, size_t n, Parts &parts);

// Raw DEFLATE to exactly FRAME_BYTES in out (which holds FRAME_BYTES). The stream has to end right there,
// with every input byte used and, when checkInks, every nibble one of the six inks.
bool inflateFrame(const uint8_t *deflated, size_t n, uint8_t *out, bool checkInks);

// Both of the above: the 960,000 panel bytes of a photo file, checked.
bool frame(const uint8_t *data, size_t n, uint8_t *out);

// First 8 bytes of the SHA-256 of the whole file, as 16 hex digits.
std::string id(const uint8_t *data, size_t n);
}  // namespace photo
