"""Writes Tests/Vectors.swift: values the frame's Python code computes, which the app's Swift code must match.

Run from the repository root:  python ios/Tests/make_vectors.py  (needs pi/requirements.txt installed)
"""

import base64
import hashlib
import os
import sys

import numpy
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from cryptography.hazmat.primitives.kdf.hkdf import HKDF
from cryptography.hazmat.primitives.serialization import Encoding, PublicFormat

here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, "..", "..", "pi"))
sys.path.insert(0, here)
from inkyframe import photo  # noqa: E402
import effects_reference  # noqa: E402

INKS = numpy.array(photo.INKS, dtype=numpy.uint8)


def pattern(width, height):
    """Ink indexes of a test picture seen upright; the Swift test builds the same."""
    y, x = numpy.mgrid[0:height, 0:width]
    return ((x * 7 + y * 13 + (x * y) % 5) % 6).astype(numpy.uint8)


def frame_sha(hang):
    upright = hang == "portrait"
    seen = pattern(1200, 1600) if upright else pattern(1600, 1200)
    # turn it the way the panel is addressed (see panel.TURN: quarter turns anticlockwise)
    turns = {"landscape": 0, "portrait": 1}[hang]
    return hashlib.sha256(photo.frame_from_inks(INKS[numpy.rot90(seen, turns)])).hexdigest()


def dither(rgb, width, height, colour):
    """The app's Floyd-Steinberg, step for step, in whole numbers."""
    palette = [[int(p * colour + s * (1 - colour) + 0.5) for p, s in zip(photo.INK_RGB[i], photo.INK_SEEN[i])]
               for i in photo.INKS]
    trunc = lambda value: int(value / 16)  # Swift divides towards zero
    here_row = [[0, 0, 0] for _ in range(width + 2)]
    out = []
    for y in range(height):
        below = [[0, 0, 0] for _ in range(width + 2)]
        for x in range(width):
            want = [min(max(rgb[y][x][c] + trunc(here_row[x + 1][c]), 0), 255) for c in range(3)]
            best = min(range(6), key=lambda i: (sum((want[c] - palette[i][c]) ** 2 for c in range(3)), i))
            out.append(best)
            for c in range(3):
                error = want[c] - palette[best][c]
                here_row[x + 2][c] += error * 7
                below[x][c] += error * 3
                below[x + 1][c] += error * 5
                below[x + 2][c] += error
        here_row = below
    return out


def test_picture(width, height):
    return [[[(x * 16) % 256, (y * 21) % 256, (x * y * 3) % 256] for x in range(width)] for y in range(height)]


key = bytes(range(32))
kid = bytes.fromhex("0a0b0c0d")
reply = b'{"i":3,"ok":true,"r":{"photos":2}}\x00\x01\x02\x03'
sealed = kid + bytes(range(100, 112)) + AESGCM(key).encrypt(bytes(range(100, 112)), reply, b"R")
phone = X25519PrivateKey.from_private_bytes(bytes(range(1, 33)))
frame = X25519PrivateKey.from_private_bytes(bytes(range(51, 83)))
paired = HKDF(hashes.SHA256(), 32, b"abc123def456", b"inkyFrame pair 1").derive(phone.exchange(frame.public_key()))
frame_public = frame.public_key().public_bytes(Encoding.Raw, PublicFormat.Raw)

lines = ["// Written by make_vectors.py from the frame's Python code. Do not edit.", "", "enum Vectors {"]
lines.append("    static let frameSHA: [String: String] = [")
for hang in ("landscape", "portrait"):
    lines.append('        "%s": "%s",' % (hang, frame_sha(hang)))
lines.append("    ]")
for colour, name in ((0.5, "ditherHalf"), (1.0, "ditherPure")):
    values = dither(test_picture(16, 12), 16, 12, colour)
    lines.append("    static let %s: [UInt8] = [%s]" % (name, ", ".join(map(str, values))))
lines.append("    static let effectSHA: [String: String] = [")
for name in sorted(effects_reference.EFFECTS):
    inks = effects_reference.apply(name, test_picture(120, 90))
    lines.append('        "%s": "%s",' % (name, hashlib.sha256(bytes(inks.astype(numpy.uint8).ravel().tolist())).hexdigest()))
lines.append("    ]")
lines.append('    static let sealedReply = "%s"' % base64.b64encode(sealed).decode())
lines.append('    static let pairedKey = "%s"' % paired.hex())
lines.append('    static let framePublic = "%s"' % base64.b64encode(frame_public).decode())
lines.append("}")
with open(os.path.join(here, "Vectors.swift"), "w") as handle:
    handle.write("\n".join(lines) + "\n")
