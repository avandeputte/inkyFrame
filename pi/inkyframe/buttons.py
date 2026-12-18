"""Button A on the side of the Inky Impression 13.3 (BCM 5, pressed is low). The other three (B, C, D) are not read."""

import logging
import threading
import time
from datetime import timedelta

log = logging.getLogger("inkyframe.buttons")

PIN_A = 5
PAIR_HOLD, RESET_HOLD = 2.0, 10.0
LET_GO = 0.3  # a button counts as let go once it has been up this long: a finger that slips for an instant still holds


class Hold:
    """What a button asks for, told from how long it is held: let go within two seconds it is a press, let go
    after two seconds it opens pairing, and at ten seconds, still down, it resets the frame."""

    def __init__(self):
        self.down = None  # when the button went down
        self.up = None  # when it came up again, until that has lasted LET_GO

    @property
    def watching(self):
        """Whether `tick` has to be called soon: the button is down, or has only just come up."""
        return self.down is not None

    def edge(self, pressed, now):
        if pressed:
            if self.down is None:
                self.down = now
            self.up = None
        elif self.down is not None and self.up is None:
            self.up = now

    def tick(self, now):
        """What the button has just asked for: "press", "pair", "reset" or None."""
        if self.down is None:
            return None
        if self.up is not None:
            if now - self.up < LET_GO:
                return None
            held = self.up - self.down
            self.down = self.up = None
            return "pair" if held >= PAIR_HOLD else "press"
        if now - self.down >= RESET_HOLD:
            # the button is still down: its release, when it comes, finds nothing to end
            self.down = None
            return "reset"
        return None


def watch(loop, on_press, on_pair, on_reset):
    """Call on_press() for a press of button A, on_pair() and on_reset() for a hold; all on the event loop.

    A press shows the next photo, held two seconds it opens pairing, held ten seconds it resets the frame.
    """
    try:
        import gpiod
        import gpiodevice
        from gpiod.line import Bias, Direction, Edge

        chip = gpiodevice.find_chip_by_platform()
        offset = chip.line_offset_from_id(PIN_A)
        settings = gpiod.LineSettings(direction=Direction.INPUT, bias=Bias.PULL_UP, edge_detection=Edge.BOTH,
                                      debounce_period=timedelta(milliseconds=30))
        request = chip.request_lines(consumer="inkyframe", config={offset: settings})
    except Exception as exc:
        log.warning("buttons are not available: %s", exc)
        return None

    def run():
        from gpiod.line import Value

        hold = Hold()
        while True:
            # while the button is down, look every 100 ms so a long hold acts without waiting for the release
            if request.wait_edge_events(timedelta(milliseconds=100) if hold.watching else None):
                for event in request.read_edge_events():
                    hold.edge(request.get_value(offset) == Value.INACTIVE, time.monotonic())
            asked = hold.tick(time.monotonic())
            if asked == "press":
                loop.call_soon_threadsafe(on_press)
            elif asked == "pair":
                loop.call_soon_threadsafe(on_pair)
            elif asked == "reset":
                loop.call_soon_threadsafe(on_reset)

    thread = threading.Thread(target=run, name="buttons", daemon=True)
    thread.start()
    return thread
