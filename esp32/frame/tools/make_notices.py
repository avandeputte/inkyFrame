"""Writes src/notices.h: the frame's two plain text screens (how to pair, how to add photos), each drawn for both
ways the frame can hang, by the Raspberry Pi version's own code (pi/inkyframe/panel.py), so both say the same.

    python3 esp32/frame/tools/make_notices.py      (needs Pillow and numpy, as the Pi version)
"""

import os
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "..", "pi"))

from inkyframe import panel  # noqa: E402

# the lines of pi/inkyframe/rotator.py
PAIR = ["Ready to pair", "Open the inkyFrame app on your iPhone", "or iPad, tap Add a frame, then hold the button",
        "on this frame for two seconds."]
PHOTOS = ["No photos yet", "Add photos in the inkyFrame app", "on your iPhone or iPad"]


def deflated(raw):
    packer = zlib.compressobj(9, zlib.DEFLATED, -15)
    return packer.compress(raw) + packer.flush()


def main():
    out = ["// Made by tools/make_notices.py from the Raspberry Pi version's notice screens. Do not edit.",
           "// Raw DEFLATE of the 960,000 panel bytes, as in a photo file.", "#pragma once", "#include <stdint.h>",
           "#include <stddef.h>", ""]
    names = []
    for what, lines in (("pair", PAIR), ("photos", PHOTOS)):
        for hang in ("landscape", "portrait"):
            data = deflated(panel.notice(lines, hang))
            name = "NOTICE_%s_%s" % (what.upper(), hang.upper())
            names.append(name)
            out.append("static const uint8_t %s[%d] = {" % (name, len(data)))
            for start in range(0, len(data), 24):
                out.append("  " + ",".join("0x%02x" % b for b in data[start:start + 24]) + ",")
            out.append("};")
            print(name, len(data), "bytes")
    out.append("")
    with open(os.path.join(HERE, "..", "src", "notices.h"), "w") as handle:
        handle.write("\n".join(out))


if __name__ == "__main__":
    main()
