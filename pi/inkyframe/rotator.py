"""Decides which photo is on the panel and when it changes."""

import asyncio
import logging
import secrets
import time

from . import panel as panels
from . import photo

log = logging.getLogger("inkyframe.rotator")


class Rotator:
    def __init__(self, store, panel):
        self.store = store
        self.panel = panel
        self._wake = asyncio.Event()
        self._want = None  # ("show", id) | ("step", +1 or -1) asked for by a phone or a button
        self._on_panel = object()  # what the panel shows now: a photo id, a notice, or unknown after a start

    # asked for from outside

    def show(self, ident):
        self._want = ("show", ident)
        self._wake.set()

    def step(self, by):
        self._want = ("step", by)
        self._wake.set()

    def poke(self):
        """Something changed (photos, settings, the clock): look again."""
        self._wake.set()

    def next_change(self, now=None):
        """Epoch seconds of the next change by itself, or None when there is none coming."""
        settings = self.store.settings
        if settings["paused"] or len(self.store.ids()) < 2:
            return None
        now = time.time() if now is None else now
        changed = min(self.store.state["changed"], now)  # a clock set back must not freeze the frame
        return self._after_quiet(max(changed + settings["interval"] * 60, now))

    def _after_quiet(self, when):
        quiet = self.store.settings["quiet"]
        if not quiet:
            return when
        local = when + self.store.state["tz"] * 60
        minute = int(local // 60) % 1440
        start, end = quiet["from"], quiet["to"]
        inside = start <= minute < end if start < end else (minute >= start or minute < end)
        if not inside:
            return when
        return (int(local // 60) + (end - minute) % 1440) * 60 - self.store.state["tz"] * 60

    # the loop

    async def run(self):
        while True:
            try:
                await self._turn()
            except Exception:
                log.exception("could not change the photo")
                await asyncio.sleep(30)

    async def _turn(self):
        want, self._want = self._want, None
        self._wake.clear()
        ids = self.store.ids()
        showing = self.store.state["showing"]
        target = showing if showing in ids else None
        if want and want[0] == "show" and want[1] in ids:
            target = want[1]
        elif want and want[0] == "step" and ids:
            target = self._neighbour(showing, want[1])
        elif ids and (target is None or self._due()):
            target = self._neighbour(showing, +1)

        if target is None:
            # no photos: the panel says what to do next, which depends on whether a phone is paired
            hang = self.store.settings["hang"]
            if self.store.state["phones"]:
                lines = ["No photos yet", "Add photos in the inkyFrame app", "on your iPhone or iPad"]
            else:
                # no line wider than the short side of the panel (1200 dots)
                lines = ["Ready to pair", "Open the inkyFrame app on your iPhone", "or iPad, tap Add a frame, then hold the button",
                         "on this frame for two seconds."]
            notice = ("notice", lines[0], hang)
            if self._on_panel != notice:
                await self._draw(panels.notice(lines, hang))
                self._on_panel = notice
                self.store.state["showing"] = None
                self.store.save()
        elif target != self._on_panel:
            raw = photo.frame(self.store.read(target))
            await self._draw(raw)
            self._on_panel = target
            self.store.state["showing"] = target
            self.store.state["changed"] = int(time.time())
            self.store.save()
            log.info("showing %s", target)

        if self._want is None:
            due = self.next_change()
            wait = None if due is None else max(1.0, min(due - time.time(), 3600))  # hourly: the clock may be set
            try:
                await asyncio.wait_for(self._wake.wait(), wait)
            except asyncio.TimeoutError:
                pass

    def _due(self):
        due = self.next_change()
        return due is not None and time.time() >= due

    def _neighbour(self, showing, by):
        ids = self.store.ids()
        if self.store.settings["order"] == "shuffle" and by > 0 and len(ids) > 1:
            queue = [i for i in self.store.state["queue"] if i in ids and i != showing]
            if not queue:
                queue = [i for i in ids if i != showing]
                for index in range(len(queue) - 1, 0, -1):
                    other = secrets.randbelow(index + 1)
                    queue[index], queue[other] = queue[other], queue[index]
            self.store.state["queue"] = queue[1:]
            return queue[0]
        if showing not in ids:
            return ids[0]
        return ids[(ids.index(showing) + by) % len(ids)]

    async def _draw(self, raw):
        await asyncio.get_running_loop().run_in_executor(None, self.panel.show, raw)
