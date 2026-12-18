"""The four buttons on the side of the Inky Impression 13.3 (A to D on BCM 5, 6, 25, 24, pressed is low)."""

import logging
import threading
import time
from datetime import timedelta

log = logging.getLogger("inkyframe.buttons")

PINS = {"A": 5, "B": 6, "C": 25, "D": 24}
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
    """Call on_press("A" | "B" | "C") for a press, on_pair() and on_reset() for a hold; all on the event loop.

    Button A alone is enough: a press shows the next photo, held two seconds it opens pairing, held ten seconds it
    resets the frame. D holds as A does (a press of D does nothing), as it always did.
    """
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

        holds = {"A": Hold(), "D": Hold()}
        while True:
            # while A or D is down, look every 100 ms so a long hold acts without waiting for the release
            watching = any(hold.watching for hold in holds.values())
            if request.wait_edge_events(timedelta(milliseconds=100) if watching else None):
                for event in request.read_edge_events():
                    name = names[event.line_offset]
                    pressed = request.get_value(event.line_offset) == Value.INACTIVE
                    if name in holds:
                        holds[name].edge(pressed, time.monotonic())
                    elif pressed:
                        loop.call_soon_threadsafe(on_press, name)
            for name, hold in holds.items():
                asked = hold.tick(time.monotonic())
                if asked == "press" and name == "A":
                    loop.call_soon_threadsafe(on_press, name)
                elif asked == "pair":
                    loop.call_soon_threadsafe(on_pair)
                elif asked == "reset":
                    loop.call_soon_threadsafe(on_reset)

    thread = threading.Thread(target=run, name="buttons", daemon=True)
    thread.start()
    return thread
