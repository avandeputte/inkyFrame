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


def _font(size):
    from PIL import ImageFont

    try:
        return ImageFont.load_default(size=size)
    except TypeError:  # Pillow before 10.1
        return ImageFont.load_default()


def _finish(image, upright):
    image = image.rotate(TURN["portrait" if upright else "landscape"], expand=True)
    return photo.frame_from_inks(photo.inks_from_image(image, dither=False))


def notice(lines, hang="landscape"):
    """Panel bytes of a plain text screen, drawn the right way up for how the frame hangs."""
    from PIL import Image, ImageDraw

    upright = hang.startswith("portrait")
    size = (photo.HEIGHT, photo.WIDTH) if upright else (photo.WIDTH, photo.HEIGHT)
    image = Image.new("RGB", size, (255, 255, 255))
    draw = ImageDraw.Draw(image)
    y = size[1] // 2 - 60 * len(lines)
    for index, line in enumerate(lines):
        font = _font(96 if index == 0 else 56)
        width = draw.textlength(line, font=font)
        draw.text(((size[0] - width) / 2, y), line, fill=(0, 0, 0), font=font)
        y += 150 if index == 0 else 90
    return _finish(image, upright)


# The "Ready to pair" screen. It is always upright, the way the frames are built: a frame that nobody has paired
# has not been told how it hangs. The second line (None) is the frame's own name, the one it has in the app's list
# of frames in range: "inkyFrame " and the four characters of Store.tag.
PAIRING = ("Ready to pair", None, "Open the inkyFrame app on your iPhone", "or iPad, tap Add a frame and pick this name,",
           "then hold the button on this frame", "for two seconds.")
TAG_CHARACTERS = "0123456789ABCDEF"


def pairing_image(tag):
    """The pairing screen upright, as a picture 1200 wide, with the name of the frame called "inkyFrame " and tag
    (None: the line of the name left empty). Also returns where the name stands: (x, y, width of "inkyFrame ",
    height of the line, width of each character of the tag). The name is put together from pieces, "inkyFrame "
    and then each character by itself, at whole dots: the ESP32 frame has this screen as a ready picture without
    the name and the pieces as small ones (esp32/frame/tools/make_notices.py), and so shows the very same dots."""
    from math import ceil

    from PIL import Image, ImageDraw

    size = (photo.HEIGHT, photo.WIDTH)
    image = Image.new("RGB", size, (255, 255, 255))
    draw = ImageDraw.Draw(image)
    y = size[1] // 2 - (150 + 150 + 90 * (len(PAIRING) - 2)) // 2
    name = None
    for index, line in enumerate(PAIRING):
        font = _font(96 if index == 0 else 84 if line is None else 56)
        if line is None:
            start = "inkyFrame "
            characters = [c for c in (tag or "") if c in TAG_CHARACTERS]
            before = ceil(draw.textlength(start, font=font))
            widths = [ceil(draw.textlength(c, font=font)) for c in characters]
            x = (size[0] - before - sum(widths)) // 2
            name = (x, y, before, sum(font.getmetrics()), widths)
            if tag is not None:
                draw.text((x, y), start, fill=(0, 0, 0), font=font)
                at = x + before
                for c, width in zip(characters, widths):
                    draw.text((at, y), c, fill=(0, 0, 0), font=font)
                    at += width
        else:
            width = draw.textlength(line, font=font)
            draw.text(((size[0] - width) / 2, y), line, fill=(0, 0, 0), font=font)
        y += 90 if index > 1 else 150
    return image, name


def pairing(tag):
    """Panel bytes of the "Ready to pair" screen of the frame called "inkyFrame " and tag."""
    return _finish(pairing_image(tag)[0], True)


# degrees, anticlockwise, to turn an upright picture so it lies the way the panel is addressed
TURN = {"landscape": 0, "portrait": 90}
