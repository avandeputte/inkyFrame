"""Writes src/notices.h: the frame's two plain text screens (how to pair, how to add photos) as the Raspberry Pi
version draws them (pi/inkyframe/panel.py), so both say the same. "No photos yet" is there for both ways the frame
can hang. "Ready to pair" is always upright and carries the frame's own name, which differs from frame to frame:
the screen is kept without the name, and the name's pieces ("inkyFrame " and each character a name can end in) as
small pictures of one bit a dot that src/core/notice.cpp puts in.

    python3 esp32/frame/tools/make_notices.py      (needs Pillow and numpy, as the Pi version)
"""

import os
import sys
import zlib

import numpy

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "..", "pi"))

from inkyframe import panel, photo  # noqa: E402

# the lines of pi/inkyframe/rotator.py
PHOTOS = ["No photos yet", "Add photos in the inkyFrame app", "on your iPhone or iPad"]
BLACK, WHITE = 0, 1


def deflated(raw):
    packer = zlib.compressobj(9, zlib.DEFLATED, -15)
    return packer.compress(raw) + packer.flush()


def table(out, name, data, comment=None):
    if comment:
        out.append("// " + comment)
    out.append("static const uint8_t %s[%d] = {" % (name, len(data)))
    for start in range(0, len(data), 24):
        out.append("  " + ",".join("0x%02x" % b for b in data[start:start + 24]) + ",")
    out.append("};")
    print(name, len(data), "bytes")


def upright_inks(image):
    """The ink of every dot of an upright picture as the panel will show it: [y][x], 1600 rows of 1200."""
    lying = photo.inks_from_image(image.rotate(panel.TURN["portrait"], expand=True), dither=False)
    return lying[::-1].T   # undoes the quarter turn: upright (x, y) lies at row 1199 - x, column y


def name_pieces():
    """The dots of "inkyFrame " and of each character, cut from the screen drawn with every character in turn, and
    checked: the pieces are all that differs from the screen without a name, and each is the same wherever it stands."""
    bare = upright_inks(panel.pairing_image(None)[0])
    start, glyphs, where = None, {}, None
    for c in panel.TAG_CHARACTERS:
        image, (x, y, before, high, widths) = panel.pairing_image(c * 4)
        inks, wide = upright_inks(image), widths[0]
        band = inks[y:y + high]
        assert set(numpy.unique(band).tolist()) <= {BLACK, WHITE}, "the name is not black on white"
        assert (inks[:y] == bare[:y]).all() and (inks[y + high:] == bare[y + high:]).all(), "the name leaves its line"
        assert (bare[y:y + high] == WHITE).all(), "the line of the name is not empty without it"
        assert (band[:, :x] == WHITE).all() and (band[:, x + before + 4 * wide:] == WHITE).all(), "the name leaves its place"
        first = band[:, x:x + before] == BLACK
        assert start is None or (first == start).all(), "inkyFrame is not drawn the same every time"
        start = first
        places = [band[:, x + before + n * wide:x + before + (n + 1) * wide] == BLACK for n in range(4)]
        assert all((place == places[0]).all() for place in places), "%s is not the same in every place" % c
        glyphs[c] = places[0]
        assert where in (None, (y, before, high)), "the line of the name moves"
        where = (y, before, high)
    return start, glyphs, where


def main():
    out = ["// Made by tools/make_notices.py from the Raspberry Pi version's notice screens. Do not edit.",
           "// Screens: raw DEFLATE of the 960,000 panel bytes, as in a photo file.", "#pragma once", "#include <stdint.h>",
           "#include <stddef.h>", ""]
    for hang in ("landscape", "portrait"):
        table(out, "NOTICE_PHOTOS_%s" % hang.upper(), deflated(panel.notice(PHOTOS, hang)))
    table(out, "NOTICE_PAIR", deflated(panel._finish(panel.pairing_image(None)[0], True)),
          "upright, the line of the frame's name left empty")
    start, glyphs, (y, before, high) = name_pieces()
    stride = (max(glyph.shape[1] for glyph in glyphs.values()) + 7) // 8
    out += ["", "// The frame's name on that screen, in dots of the upright picture: its line begins NOTICE_NAME_Y from the top and",
            "// is NOTICE_NAME_HIGH high. The pieces are one bit a dot, the leftmost dot of a row the highest bit of its first",
            "// byte: \"inkyFrame \" (NOTICE_NAME_START_WIDE dots wide), then each character, NOTICE_NAME_WIDE of it wide in",
            "// rows of NOTICE_NAME_STRIDE bytes.",
            "static const int NOTICE_NAME_Y = %d, NOTICE_NAME_HIGH = %d, NOTICE_NAME_START_WIDE = %d, NOTICE_NAME_STRIDE = %d;"
            % (y, high, before, stride),
            'static const char NOTICE_NAME_CHARACTERS[] = "%s";' % panel.TAG_CHARACTERS,
            "static const uint8_t NOTICE_NAME_WIDE[%d] = {%s};" % (len(glyphs), ", ".join(str(glyphs[c].shape[1]) for c in panel.TAG_CHARACTERS))]
    table(out, "NOTICE_NAME_START", numpy.packbits(start, axis=1).tobytes())
    out.append("static const uint8_t NOTICE_NAME_GLYPHS[%d][%d] = {" % (len(glyphs), high * stride))
    for c in panel.TAG_CHARACTERS:
        rows = numpy.zeros((high, stride * 8), dtype=bool)
        rows[:, :glyphs[c].shape[1]] = glyphs[c]
        data = numpy.packbits(rows, axis=1).tobytes()
        out.append("  {  // " + c)
        for at in range(0, len(data), 24):
            out.append("    " + ",".join("0x%02x" % b for b in data[at:at + 24]) + ",")
        out.append("  },")
    out.append("};")
    out.append("")
    with open(os.path.join(HERE, "..", "src", "notices.h"), "w") as handle:
        handle.write("\n".join(out))


if __name__ == "__main__":
    main()
