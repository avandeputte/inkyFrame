"""The frame's own Wi-Fi network, on only while a phone sends or fetches photos, and the HTTP server on it."""

import asyncio
import logging
import secrets
import time

from aiohttp import web

from . import photo
from .service import Refused

log = logging.getLogger("inkyframe.hotspot")

CONNECTION = "inkyframe-hotspot"
ADDRESS = "10.42.0.1"
PORT = 8080
IDLE_SECONDS = 180
_LETTERS = "abcdefghjkmnpqrstuvwxyz23456789"


class Hotspot:
    def __init__(self, interface="wlan0", fake_port=None):
        self.interface = interface
        self.fake_port = fake_port  # tests: no Wi-Fi, just the HTTP server on localhost
        self.service = None  # set by main, to store what arrives
        self.state = "off"
        self._details = None
        self._task = None
        self._runner = None
        self._touched = 0.0

    def start(self):
        """Begin bringing the network up (or keep it up) and say how to join it."""
        self._touched = time.monotonic()
        if self.state in ("starting", "on"):
            return self._details
        host, port = ("127.0.0.1", self.fake_port) if self.fake_port else (ADDRESS, PORT)
        # an open network, to keep joining simple; "psk" stays in the reply, empty, and uploads need the token
        self._details = {"ssid": "inkyFrame-" + _random(4), "psk": "",
                         "url": "http://%s:%d" % (host, port), "token": secrets.token_hex(16), "idle": IDLE_SECONDS}
        self.state = "starting"
        self._task = asyncio.get_running_loop().create_task(self._run(host, port))
        return self._details

    def stop(self):
        if self._task is not None:
            self._task.cancel()
            self._task = None

    async def _run(self, host, port):
        try:
            if not self.fake_port:
                await self._wifi_up()
            app = web.Application(client_max_size=photo.FILE_MAX + 4096)
            app.add_routes([web.get("/ping", self._ping), web.put("/photo", self._photo),
                            web.get("/photo/{id}", self._fetch)])
            self._runner = web.AppRunner(app, access_log=None)
            await self._runner.setup()
            await web.TCPSite(self._runner, host, port).start()
            if not self.fake_port:
                await asyncio.sleep(2)  # the radio beacons a moment after the connection reports up
            self.state = "on"
            log.info("hotspot %s is up", self._details["ssid"])
            while time.monotonic() - self._touched < IDLE_SECONDS:
                await asyncio.sleep(5)
            log.info("hotspot idle, turning it off")
        except asyncio.CancelledError:
            pass
        except Exception:
            log.exception("hotspot failed")
            self.state = "failed"
        finally:
            await asyncio.shield(self._down())

    async def _down(self):
        if self._runner is not None:
            await self._runner.cleanup()
            self._runner = None
        if not self.fake_port:
            await _nmcli("connection", "down", CONNECTION, check=False)
            await _nmcli("connection", "delete", CONNECTION, check=False)
            # with no saved network (the normal case) the radio goes off; a Pi still set up for a
            # network, as while testing over SSH, is left to rejoin it
            saved = await _run("nmcli", "-t", "-f", "TYPE", "connection", "show", check=False)
            if "802-11-wireless" not in saved:
                await _nmcli("radio", "wifi", "off", check=False)
        if self.state != "failed":
            self.state = "off"
        self._details = None

    async def _wifi_up(self):
        details = self._details
        await _run("rfkill", "unblock", "wifi", check=False)
        await _nmcli("radio", "wifi", "on")
        await _nmcli("connection", "delete", CONNECTION, check=False)
        await _nmcli("connection", "add", "type", "wifi", "ifname", self.interface, "con-name", CONNECTION,
                     "autoconnect", "no", "ssid", details["ssid"], "--",
                     "wifi.mode", "ap", "wifi.band", "bg", "wifi.channel", "6",
                     "ipv4.method", "shared", "ipv4.addresses", ADDRESS + "/24", "ipv6.method", "disabled")
        await _nmcli("connection", "up", CONNECTION)

    async def _ping(self, request):
        return web.json_response({"ok": True})

    async def _photo(self, request):
        if not secrets.compare_digest(request.headers.get("X-Frame-Token", ""), self._details["token"]):
            return web.json_response({"e": "unpaired"}, status=403)
        self._touched = time.monotonic()
        data = await request.read()
        try:
            kept = self.service.keep(data)
        except Refused as refused:
            return web.json_response({"e": refused.code}, status=507 if refused.code == "full" else 400)
        self._touched = time.monotonic()
        return web.json_response({"id": kept["id"], "have": kept["have"]})


    async def _fetch(self, request):
        if not secrets.compare_digest(request.headers.get("X-Frame-Token", ""), self._details["token"]):
            return web.json_response({"e": "unpaired"}, status=403)
        self._touched = time.monotonic()
        store = self.service.store
        ident = request.match_info["id"]
        if not store.has(ident):
            return web.json_response({"e": "not_found"}, status=404)
        return web.Response(body=store.read(ident), content_type="application/octet-stream")


def _random(length):
    return "".join(secrets.choice(_LETTERS) for _ in range(length))


async def _nmcli(*args, check=True):
    return await _run("nmcli", *args, check=check)


async def _run(*command, check=True):
    process = await asyncio.create_subprocess_exec(*command, stdout=asyncio.subprocess.PIPE,
                                                   stderr=asyncio.subprocess.STDOUT)
    output, _ = await process.communicate()
    text = output.decode("utf-8", "replace").strip()
    if check and process.returncode != 0:
        raise RuntimeError("%s failed: %s" % (command[0], text))
    return text
