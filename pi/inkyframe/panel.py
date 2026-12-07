"""The display: the real Inky Impression 13.3, or a PNG file when there is no panel (--simulate)."""

import logging
import os

import numpy

from . import photo

log = logging.getLogger("inkyframe.panel")


class InkyPanel:
    def __init__(self):
        from inky.inky_el133uf1 import Inky

        self._inky = Inky()

    def show(self, raw):
        self._inky.buf = numpy.ascontiguousarray(photo.inks_from_frame(raw))
        self._inky.show()


class SimulatedPanel:
    def __init__(self, path):
        self.path = path
        self.shown = 0

    def show(self, raw):
        temp = self.path + ".new.png"
        photo.image_from_frame(raw).save(temp)
        os.replace(temp, self.path)
        self.shown += 1
        log.info("simulated panel drew %s", self.path)


def notice(lines, hang="landscape"):
    """Panel bytes of a plain text screen, drawn the right way up for how the frame hangs."""
    from PIL import Image, ImageDraw, ImageFont

    upright = hang.startswith("portrait")
    size = (photo.HEIGHT, photo.WIDTH) if upright else (photo.WIDTH, photo.HEIGHT)
    image = Image.new("RGB", size, (255, 255, 255))
    draw = ImageDraw.Draw(image)
    y = size[1] // 2 - 60 * len(lines)
    for index, line in enumerate(lines):
        try:
            font = ImageFont.load_default(size=96 if index == 0 else 56)
        except TypeError:  # Pillow before 10.1
            font = ImageFont.load_default()
        width = draw.textlength(line, font=font)
        draw.text(((size[0] - width) / 2, y), line, fill=(0, 0, 0), font=font)
        y += 150 if index == 0 else 90
    image = image.rotate(TURN[hang], expand=True)
    return photo.frame_from_inks(photo.inks_from_image(image, dither=False))


# degrees, anticlockwise, to turn an upright picture so it lies the way the panel is addressed
TURN = {"landscape": 0, "landscape-flipped": 180, "portrait-left": 270, "portrait-right": 90}
