"""The photo file (.ifp) of docs/PROTOCOL.md: read, check, and, for tests and the command line, make."""

import hashlib
import io
import struct
import zlib

import numpy

MAGIC = b"IFP1"
WIDTH, HEIGHT = 1600, 1200
FRAME_BYTES = WIDTH * HEIGHT // 2
THUMB_MAX = 16384
FILE_MAX = 2 * 1024 * 1024
INKS = (0, 1, 2, 3, 5, 6)  # black, white, yellow, red, blue, green
INK_RGB = {0: (0, 0, 0), 1: (255, 255, 255), 2: (255, 255, 0), 3: (255, 0, 0), 5: (0, 0, 255), 6: (0, 255, 0)}
# how the inks really look, for dithering (Pimoroni's measured palette for this glass)
INK_SEEN = {0: (0, 0, 0), 1: (161, 164, 165), 2: (208, 190, 71), 3: (156, 72, 75), 5: (61, 59, 94), 6: (58, 91, 70)}

_VALID = numpy.zeros(256, dtype=bool)
for _a in INKS:
    for _b in INKS:
        _VALID[(_a << 4) | _b] = True


class BadPhoto(ValueError):
    pass


def photo_id(data):
    return hashlib.sha256(data).hexdigest()[:16]


def split(data):
    """(thumbnail, deflated frame) of a photo file, after checking its header."""
    if len(data) < 16 or data[:4] != MAGIC:
        raise BadPhoto("not a photo file")
    width, height, thumb_len, frame_len = struct.unpack_from("<HHII", data, 4)
    if (width, height) != (WIDTH, HEIGHT):
        raise BadPhoto("wrong size")
    if thumb_len > THUMB_MAX or 16 + thumb_len + frame_len != len(data):
        raise BadPhoto("wrong lengths")
    return data[16:16 + thumb_len], data[16 + thumb_len:]


def frame(data):
    """The 960,000 bytes for the panel, checked."""
    _, deflated = split(data)
    inflater = zlib.decompressobj(-15)
    try:
        raw = inflater.decompress(deflated, FRAME_BYTES)
        # the stream must end right there: anything more that inflates is too much
        more = inflater.decompress(inflater.unconsumed_tail, 1)
    except zlib.error as exc:
        raise BadPhoto("frame does not inflate") from exc
    if len(raw) != FRAME_BYTES or more or not inflater.eof or inflater.unused_data:
        raise BadPhoto("frame is not %d bytes" % FRAME_BYTES)
    if not _VALID[numpy.frombuffer(raw, dtype=numpy.uint8)].all():
        raise BadPhoto("frame has a value that is no ink")
    return raw


def thumbnail(data):
    return split(data)[0]


def inks_from_frame(raw):
    """Panel bytes to a 1200 by 1600 array of ink codes, the picture as it looks."""
    packed = numpy.frombuffer(raw, dtype=numpy.uint8)
    nibbles = numpy.empty(FRAME_BYTES * 2, dtype=numpy.uint8)
    nibbles[0::2] = packed >> 4
    nibbles[1::2] = packed & 0x0F
    half = HEIGHT // 2
    turned = numpy.hstack((nibbles[:WIDTH * half].reshape(WIDTH, half), nibbles[WIDTH * half:].reshape(WIDTH, half)))
    return numpy.rot90(turned, 1)


def frame_from_inks(inks):
    """A 1200 by 1600 array of ink codes to panel bytes."""
    turned = numpy.rot90(numpy.asarray(inks, dtype=numpy.uint8), -1)
    half = HEIGHT // 2
    flat = numpy.concatenate((turned[:, :half].flatten(), turned[:, half:].flatten()))
    return ((flat[0::2] << 4) | flat[1::2]).astype(numpy.uint8).tobytes()


def image_from_frame(raw):
    """A PIL picture of panel bytes, in the pure colours."""
    from PIL import Image

    lut = numpy.zeros((7, 3), dtype=numpy.uint8)
    for ink, rgb in INK_RGB.items():
        lut[ink] = rgb
    return Image.fromarray(lut[inks_from_frame(raw)], "RGB")


def inks_from_image(image, dither=True):
    """Fit a PIL picture to the panel and turn it into ink codes."""
    from PIL import Image, ImageOps

    image = ImageOps.fit(ImageOps.exif_transpose(image).convert("RGB"), (WIDTH, HEIGHT), Image.Resampling.LANCZOS)
    palette = Image.new("P", (1, 1))
    seen = INK_SEEN if dither else INK_RGB
    palette.putpalette([v for ink in INKS for v in seen[ink]])
    indexed = image.quantize(6, palette=palette, dither=Image.Dither.FLOYDSTEINBERG if dither else Image.Dither.NONE)
    return numpy.array(INKS, dtype=numpy.uint8)[numpy.array(indexed, dtype=numpy.uint8)]


def build(inks):
    """A photo file from ink codes, with its thumbnail."""
    from PIL import Image

    raw = frame_from_inks(inks)
    small = image_from_frame(raw).resize((320, 240), Image.Resampling.BOX)
    for quality in (70, 50, 30, 15):
        out = io.BytesIO()
        small.save(out, "JPEG", quality=quality)
        thumb = out.getvalue()
        if len(thumb) <= THUMB_MAX:
            break
    deflater = zlib.compressobj(9, zlib.DEFLATED, -15)
    deflated = deflater.compress(raw) + deflater.flush()
    return MAGIC + struct.pack("<HHII", WIDTH, HEIGHT, len(thumb), len(deflated)) + thumb + deflated
