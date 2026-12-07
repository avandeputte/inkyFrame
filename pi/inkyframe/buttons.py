"""The four buttons on the side of the Inky Impression 13.3 (A to D on BCM 5, 6, 25, 24, pressed is low)."""

import logging
import threading
import time
from datetime import timedelta

log = logging.getLogger("inkyframe.buttons")

PINS = {"A": 5, "B": 6, "C": 25, "D": 24}
PAIR_HOLD, FORGET_HOLD = 2.0, 10.0


def watch(loop, on_press, on_pair, on_forget):
    """Call on_press("A" | "B" | "C") for a press, on_pair() and on_forget() for D held; all on the event loop."""
    try:
        import gpiod
        import gpiodevice
        from gpiod.line import Bias, Direction, Edge

        chip = gpiodevice.find_chip_by_platform()
        offsets = {name: chip.line_offset_from_id(pin) for name, pin in PINS.items()}
        names = {offset: name for name, offset in offsets.items()}
        settings = gpiod.LineSettings(direction=Direction.INPUT, bias=Bias.PULL_UP, edge_detection=Edge.BOTH,
                                      debounce_period=timedelta(milliseconds=30))
        request = chip.request_lines(consumer="inkyframe", config={tuple(offsets.values()): settings})
    except Exception as exc:
        log.warning("buttons are not available: %s", exc)
        return None

    def run():
        from gpiod.line import Value

        down_since = None
        while True:
            # while D is down, look every 200 ms so a long hold acts without waiting for the release
            if request.wait_edge_events(timedelta(milliseconds=200) if down_since else None):
                for event in request.read_edge_events():
                    name = names[event.line_offset]
                    pressed = request.get_value(event.line_offset) == Value.INACTIVE
                    if name == "D":
                        if pressed and down_since is None:
                            down_since = time.monotonic()
                        elif not pressed and down_since is not None:
                            if time.monotonic() - down_since >= PAIR_HOLD:
                                loop.call_soon_threadsafe(on_pair)
                            down_since = None
                    elif pressed:
                        loop.call_soon_threadsafe(on_press, name)
            elif down_since and time.monotonic() - down_since >= FORGET_HOLD:
                loop.call_soon_threadsafe(on_forget)
                down_since = None

    thread = threading.Thread(target=run, name="buttons", daemon=True)
    thread.start()
    return thread
