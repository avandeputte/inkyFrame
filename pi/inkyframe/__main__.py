"""Run the frame:  python -m inkyframe [--simulate]   or add a picture by hand:  python -m inkyframe add photo.jpg"""

import argparse
import asyncio
import logging
import sys
import time

from . import __version__, photo
from .hotspot import Hotspot
from .rotator import Rotator
from .service import Service
from .store import Store

log = logging.getLogger("inkyframe")


def main(argv=None):
    parser = argparse.ArgumentParser(prog="inkyframe", description="Photo frame on an Inky Impression 13.3")
    parser.add_argument("--data", default="/var/lib/inkyframe", help="where photos and settings are kept")
    parser.add_argument("--simulate", metavar="PNG", help="no panel: draw into this PNG file instead")
    parser.add_argument("--no-bluetooth", action="store_true", help="no radio (with --simulate, on a desk)")
    parser.add_argument("--no-buttons", action="store_true")
    parser.add_argument("--interface", default="wlan0", help="Wi-Fi interface for the hotspot")
    parser.add_argument("--verbose", action="store_true")
    parser.add_argument("--version", action="version", version=__version__)
    commands = parser.add_subparsers(dest="command")
    add = commands.add_parser("add", help="fit, dither and store pictures (the running frame picks them up)")
    add.add_argument("files", nargs="+")
    args = parser.parse_args(argv)
    logging.basicConfig(level=logging.DEBUG if args.verbose else logging.INFO,
                        format="%(levelname)s %(name)s: %(message)s")
    if args.command == "add":
        return _add(args)
    try:
        asyncio.run(_run(args))
    except KeyboardInterrupt:
        pass
    return 0


def _add(args):
    import os

    from PIL import Image

    folder = os.path.join(args.data, "photos")
    os.makedirs(folder, exist_ok=True)
    for path in args.files:
        with Image.open(path) as image:
            data = photo.build(photo.inks_from_image(image))
        target = os.path.join(folder, photo.photo_id(data) + ".ifp")
        with open(target + ".part", "wb") as handle:
            handle.write(data)
        os.replace(target + ".part", target)
        print("%s  %s  %d KB" % (photo.photo_id(data), path, len(data) // 1024))
    print("The frame takes them in when it starts:  sudo systemctl restart inkyframe")
    return 0


async def _run(args):
    loop = asyncio.get_running_loop()
    store = Store(args.data)
    if args.simulate:
        from .panel import SimulatedPanel

        panel = SimulatedPanel(args.simulate)
    else:
        from .panel import InkyPanel

        panel = InkyPanel()
    rotator = Rotator(store, panel)
    hotspot = Hotspot(args.interface)
    radio = None
    if not args.no_bluetooth:
        from .ble import Radio

        radio = Radio(loop)
    service = Service(store, rotator, radio.send if radio else lambda fragment: None, hotspot, _set_clock)
    hotspot.service = service
    if radio:
        radio.service = service
        await radio.start()
    if not args.no_buttons and not args.simulate:
        from . import buttons

        def pressed(name):
            if name == "A":
                rotator.step(+1)
            elif name == "B":
                rotator.step(-1)
            elif name == "C":
                store.set({"paused": not store.settings["paused"]})
                rotator.poke()

        def reset():
            log.info("button D held ten seconds: every phone, photo and setting is gone")
            service.reset()

        buttons.watch(loop, pressed, service.open_pairing, reset)
    log.info("inkyFrame %s, frame %s, %d photos", __version__, store.state["id"], len(store.ids()))
    await rotator.run()


def _set_clock(seconds):
    """The frame has no network and no clock chip: a phone tells it the time."""
    try:
        time.clock_settime(time.CLOCK_REALTIME, seconds)
        log.info("clock set by a phone")
    except OSError as exc:
        log.warning("could not set the clock: %s", exc)


if __name__ == "__main__":
    sys.exit(main())
