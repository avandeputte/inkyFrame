#include "photo.h"

#include <stdlib.h>
#include <string.h>

#include "crypto.h"

#ifdef ESP_PLATFORM
#include "rom/miniz.h"   // the inflater in the chip's ROM
#else
#include "miniz.h"
#endif

namespace photo {

static uint32_t le16(const uint8_t *p) { return p[0] | (p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return p[0] | (p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

bool split(const uint8_t *data, size_t n, Parts &parts) {
  if (n < 16 || memcmp(data, "IFP1", 4) != 0) return false;
  if (le16(data + 4) != WIDTH || le16(data + 6) != HEIGHT) return false;
  uint32_t thumbLen = le32(data + 8), frameLen = le32(data + 12);
  if (thumbLen > THUMB_MAX || (uint64_t)16 + thumbLen + frameLen != n) return false;
  parts.thumb = data + 16;
  parts.thumbLen = thumbLen;
  parts.deflated = data + 16 + thumbLen;
  parts.deflatedLen = frameLen;
  return true;
}

static bool inkPair[256];
static bool inkPairReady = false;

bool inflateFrame(const uint8_t *deflated, size_t n, uint8_t *out, bool checkInks) {
  // the decompressor is about 11 KB: never on a task's stack
  tinfl_decompressor *d = (tinfl_decompressor *)malloc(sizeof(tinfl_decompressor));
  if (!d) return false;
  tinfl_init(d);
  size_t inLen = n, outLen = FRAME_BYTES;
  tinfl_status status = tinfl_decompress(d, deflated, &inLen, out, out, &outLen, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
  free(d);
  // DONE means the stream ended; it did so with exactly the panel's bytes, and nothing came after it
  if (status != TINFL_STATUS_DONE || outLen != FRAME_BYTES || inLen != n) return false;
  if (!checkInks) return true;
  if (!inkPairReady) {
    static const uint8_t inks[] = {0, 1, 2, 3, 5, 6};
    for (uint8_t a : inks)
      for (uint8_t b : inks) inkPair[(a << 4) | b] = true;
    inkPairReady = true;
  }
  for (size_t i = 0; i < FRAME_BYTES; i++)
    if (!inkPair[out[i]]) return false;
  return true;
}

bool frame(const uint8_t *data, size_t n, uint8_t *out) {
  Parts parts;
  return split(data, n, parts) && inflateFrame(parts.deflated, parts.deflatedLen, out, true);
}

std::string id(const uint8_t *data, size_t n) {
  uint8_t digest[32];
  crypto::sha256(data, n, digest);
  return crypto::hex(digest, 8);
}

}  // namespace photo
