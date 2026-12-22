"""The frame's logic without a radio or a panel: photo files, the protocol, rotation, the hotspot's HTTP side."""

import asyncio
import base64
import hashlib
import json
import os
import struct
import time

import numpy
import pytest
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey, X25519PublicKey
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from cryptography.hazmat.primitives.kdf.hkdf import HKDF
from cryptography.hazmat.primitives.serialization import Encoding, PublicFormat
from PIL import Image

from inkyframe import panel as panels
from inkyframe import photo
from inkyframe.buttons import Hold
from inkyframe.hotspot import Hotspot
from inkyframe.rotator import Rotator
from inkyframe.service import ENCRYPTED, FIRST, LAST, Service
from inkyframe.store import Store


def picture(seed):
    rng = numpy.random.default_rng(seed)
    inks = numpy.array(photo.INKS, dtype=numpy.uint8)[rng.integers(0, 6, (12, 16))]
    return photo.build(numpy.kron(inks, numpy.ones((100, 100), dtype=numpy.uint8)))


def test_frame_bytes_match_the_pimoroni_driver():
    """Our packing is what inky_el133uf1.Inky.show() sends to the two controllers."""
    rng = numpy.random.default_rng(1)
    inks = numpy.array(photo.INKS, dtype=numpy.uint8)[rng.integers(0, 6, (1200, 1600))]
    turned = numpy.rot90(inks, -1)  # Inky._transform with no flips
    buf_a, buf_b = turned[:, :600].flatten(), turned[:, 600:].flatten()
    theirs = b"".join((((b[::2] << 4) & 0xF0) | (b[1::2] & 0x0F)).astype("uint8").tobytes() for b in (buf_a, buf_b))
    assert photo.frame_from_inks(inks) == theirs
    assert (photo.inks_from_frame(theirs) == inks).all()


def test_photo_file_round_trip_and_checks():
    data = picture(2)
    raw = photo.frame(data)
    assert len(raw) == photo.FRAME_BYTES
    assert photo.thumbnail(data)[:2] == b"\xff\xd8"
    assert len(data) < 100_000
    with pytest.raises(photo.BadPhoto):
        photo.frame(b"nope" + data[4:])
    with pytest.raises(photo.BadPhoto):
        photo.frame(data[:-10])
    bad = numpy.zeros((1200, 1600), dtype=numpy.uint8)
    bad[5, 5] = 4  # not an ink
    with pytest.raises(photo.BadPhoto):
        photo.frame(_raw_file(bad))


def _raw_file(inks):
    import zlib

    deflater = zlib.compressobj(6, zlib.DEFLATED, -15)
    deflated = deflater.compress(photo.frame_from_inks(inks)) + deflater.flush()
    return photo.MAGIC + struct.pack("<HHII", 1600, 1200, 0, len(deflated)) + deflated


def test_dither_uses_only_inks():
    image = Image.linear_gradient("L").resize((800, 600)).convert("RGB")
    inks = photo.inks_from_image(image)
    assert inks.shape == (1200, 1600)
    assert set(numpy.unique(inks)) <= set(photo.INKS)


class Phone:
    """What the app does, in a few lines."""

    def __init__(self, service, mtu=64):
        self.service, self.mtu = service, mtu
        self.inbox, self.parts = [], bytearray()
        self.key = self.kid = self.session = None
        self.n = 0
        service.send = self.receive

    def receive(self, fragment):
        assert len(fragment) <= self.mtu
        if fragment[0] & FIRST:
            self.parts = bytearray()
        self.parts += fragment[1:]
        if fragment[0] & LAST:
            body = bytes(self.parts)
            if fragment[0] & ENCRYPTED:
                assert body[:4].hex() == self.kid
                body = AESGCM(self.key).decrypt(body[4:16], body[16:], b"R")
            text, _, blob = body.partition(b"\x00")
            self.inbox.append((json.loads(text), blob))

    def send(self, body, encrypted):
        flags = 0
        if encrypted:
            nonce = os.urandom(12)
            body = bytes.fromhex(self.kid) + nonce + AESGCM(self.key).encrypt(nonce, body, b"Q")
            flags = ENCRYPTED
        room = 100
        for start in range(0, len(body), room):
            mark = flags | (FIRST if start == 0 else 0) | (LAST if start + room >= len(body) else 0)
            self.service.on_rx(bytes([mark]) + body[start:start + room])

    def plain(self, command, **args):
        self.send(json.dumps({"i": 1, "c": command, "a": args}).encode(), False)
        return self.inbox.pop()[0]

    def ask(self, command, blob=False, **args):
        self.n += 1
        self.send(json.dumps({"i": self.n, "c": command, "a": args, "s": self.session, "n": self.n}).encode(), True)
        reply, data = self.inbox.pop()
        return (reply, data) if blob else reply

    def hello(self):
        reply = self.plain("hello", mtu=self.mtu)
        self.session, self.n = reply["r"]["s"], 0
        return reply["r"]

    def pair(self):
        mine = X25519PrivateKey.generate()
        public = base64.b64encode(mine.public_key().public_bytes(Encoding.Raw, PublicFormat.Raw)).decode()
        reply = self.plain("pair", pub=public, name="Test phone")
        if reply["ok"]:
            theirs = X25519PublicKey.from_public_bytes(base64.b64decode(reply["r"]["pub"]))
            frame_id = self.service.store.state["id"].encode()
            self.key = HKDF(hashes.SHA256(), 32, frame_id, b"inkyFrame pair 1").derive(mine.exchange(theirs))
            self.kid = reply["r"]["kid"]
        return reply

    def upload(self, data, chunk=180):
        reply = self.ask("put_begin", size=len(data), sha=hashlib.sha256(data).hexdigest())
        if not reply["ok"] or reply["r"]["have"]:
            return reply
        for offset in range(0, len(data), chunk):
            self.service.on_data(struct.pack("<I", offset) + data[offset:offset + chunk])
        return self.ask("put_end")


class FakeRotator:
    def __init__(self):
        self.calls = []

    def poke(self):
        self.calls.append("poke")

    def show(self, ident):
        self.calls.append(("show", ident))

    def step(self, by):
        self.calls.append(("step", by))

    def next_change(self):
        return None


@pytest.fixture
def frame(tmp_path):
    store = Store(str(tmp_path))
    service = Service(store, FakeRotator(), lambda fragment: None)
    return service


def test_pairing_needs_the_button(frame):
    phone = Phone(frame)
    assert phone.hello()["pairing"] is False
    assert phone.pair() == {"i": 1, "ok": False, "e": "pairing_closed"}
    frame.open_pairing()
    assert phone.hello()["pairing"] is True
    assert phone.pair()["ok"]
    assert not frame.pairing_open()  # one phone per press
    assert phone.ask("status")["r"]["photos"] == 0


def test_unpaired_and_replayed_requests_are_refused(frame):
    phone = Phone(frame)
    frame.open_pairing()
    phone.hello()
    phone.pair()
    assert phone.ask("status")["ok"]

    recorded = []
    real = frame.on_rx
    frame.on_rx = lambda data: (recorded.append(data), real(data))
    assert phone.ask("settings")["ok"]
    frame.on_rx = real
    for fragment in recorded:  # the same bytes again
        frame.on_rx(fragment)
    assert phone.inbox.pop()[0]["e"] == "stale"

    phone.hello()  # a new session makes every older message stale too
    for fragment in recorded:
        frame.on_rx(fragment)
    assert phone.inbox.pop()[0]["e"] == "stale"

    stranger = Phone(frame)
    stranger.session, stranger.kid, stranger.key = phone.session, "01020304", os.urandom(32)
    stranger.send(b'{"i":1,"c":"status","s":"x","n":1}', True)
    assert stranger.inbox.pop()[0] == {"i": None, "ok": False, "e": "unpaired"}
    stranger.kid = phone.kid  # right key id, wrong key
    stranger.send(b'{"i":1,"c":"status","s":"x","n":1}', True)
    assert stranger.inbox.pop()[0]["e"] == "unpaired"
    assert stranger.plain("status")["e"] == "unpaired"  # nothing but hello and pair in the clear


def paired(frame, mtu=64):
    phone = Phone(frame, mtu)
    frame.open_pairing()
    phone.hello()
    phone.pair()
    return phone


def test_upload_list_thumb_delete(frame):
    phone = paired(frame)
    first, second = picture(3), picture(4)
    reply = phone.upload(first)
    assert reply["ok"] and reply["r"]["id"] == photo.photo_id(first) and reply["r"]["photos"] == 1
    assert phone.upload(first)["r"]["have"] is True
    assert phone.upload(second)["r"]["photos"] == 2
    listed = phone.ask("list")["r"]
    assert [p["id"] for p in listed["photos"]] == [photo.photo_id(first), photo.photo_id(second)]
    assert listed["total"] == 2 and listed["more"] is False
    reply, blob = phone.ask("thumb", blob=True, id=photo.photo_id(first))
    assert reply["ok"] and blob == photo.thumbnail(first)
    assert phone.ask("thumb", id="0" * 16)["e"] == "not_found"
    # the whole file back, piece by piece, as a backup reads it
    back = b""
    while True:
        reply, piece = phone.ask("get", blob=True, id=photo.photo_id(first), at=len(back))
        assert reply["ok"] and reply["r"]["size"] == len(first) and 0 < len(piece) <= 12000
        back += piece
        if len(back) >= reply["r"]["size"]:
            break
    assert back == first
    assert phone.ask("get", id=photo.photo_id(first), at=len(first))["e"] == "bad_request"
    assert phone.ask("get", id=photo.photo_id(first), at=-1)["e"] == "bad_request"
    assert phone.ask("get", id="0" * 16)["e"] == "not_found"
    assert phone.ask("show", id=photo.photo_id(second))["ok"]
    assert ("show", photo.photo_id(second)) in frame.rotator.calls
    assert phone.ask("delete", ids=[photo.photo_id(first), "nope"])["r"]["deleted"] == 1
    assert not os.path.exists(frame.store.path(photo.photo_id(first)))
    # kept across a restart, and a file put there by hand (python -m inkyframe add) is taken in
    with open(frame.store.path(photo.photo_id(first)), "wb") as handle:
        handle.write(first)
    with open(frame.store.path("f" * 16), "wb") as handle:
        handle.write(b"junk")
    again = Store(frame.store.root)
    assert again.ids() == [photo.photo_id(second), photo.photo_id(first)]
    assert not os.path.exists(frame.store.path("f" * 16))
    again.delete([photo.photo_id(first)])
    again = Store(frame.store.root)
    assert again.ids() == [photo.photo_id(second)] and again.phone(phone.kid)


def test_broken_uploads(frame):
    phone = paired(frame)
    data = picture(5)
    sha = hashlib.sha256(data).hexdigest()
    assert phone.ask("put_begin", size=len(data), sha=sha)["ok"]
    frame.on_data(struct.pack("<I", 0) + data[:100])
    frame.on_data(struct.pack("<I", 200) + data[200:300])  # a gap
    assert phone.ask("put_end")["e"] == "bad_size"
    assert phone.ask("put_begin", size=len(data), sha="0" * 64)["ok"]
    frame.on_data(struct.pack("<I", 0) + data)
    assert phone.ask("put_end")["e"] == "bad_hash"
    junk = b"IFP1" + bytes(200)
    assert phone.upload(junk)["e"] == "bad_photo"
    assert phone.ask("put_begin", size=10 ** 8, sha=sha)["e"] == "bad_size"
    assert phone.ask("put_end")["e"] == "bad_request"
    assert frame.store.ids() == []


def test_settings_and_time(frame):
    phone = paired(frame)
    clock = []
    frame.set_clock = clock.append
    assert phone.ask("status")["r"]["clock"] is False
    assert phone.ask("time", t=int(time.time()) + 500, tz=-480)["ok"]
    assert len(clock) == 1 and frame.store.state["tz"] == -480
    assert phone.ask("status")["r"]["clock"] is True
    reply = phone.ask("set", interval=30, order="shuffle", quiet={"from": 1320, "to": 420}, hang="portrait",
                      name="Hallway")
    assert reply["r"] == {"name": "Hallway", "interval": 30, "order": "shuffle",
                          "quiet": {"from": 1320, "to": 420}, "hang": "portrait", "paused": False}
    assert phone.ask("set", hang="portrait-left")["e"] == "bad_request"
    assert phone.ask("set", interval=1)["e"] == "bad_request"
    assert phone.ask("set", colour="red")["e"] == "bad_request"
    assert phone.ask("settings")["r"]["interval"] == 30
    assert phone.ask("unpair")["ok"]
    assert phone.ask("status")["e"] == "unpaired"


def test_small_mtu_and_long_list(frame):
    phone = paired(frame, mtu=23)
    frame.store.state["photos"] = [{"id": "%016x" % n, "t": n, "s": 1} for n in range(120)]
    first = phone.ask("list")["r"]
    assert len(first["photos"]) == 50 and first["more"] and first["total"] == 120
    assert len(phone.ask("list", **{"from": 100})["r"]["photos"]) == 20


class Panel:
    def __init__(self):
        self.frames = []

    def show(self, raw):
        self.frames.append(raw)


def test_rotation(tmp_path):
    async def go():
        store = Store(str(tmp_path))
        panel = Panel()
        rotator = Rotator(store, panel)
        task = asyncio.create_task(rotator.run())

        async def settle():
            for _ in range(200):
                await asyncio.sleep(0.01)
                if rotator._want is None and not rotator._wake.is_set():
                    await asyncio.sleep(0.05)
                    return

        await settle()
        assert len(panel.frames) == 1 and store.state["showing"] is None  # the "no photos" screen
        ids = [store.add(picture(n))[0] for n in (6, 7, 8)]
        rotator.poke()
        await settle()
        assert store.state["showing"] == ids[0] and len(panel.frames) == 2
        assert panel.frames[-1] == photo.frame(store.read(ids[0]))
        rotator.step(+1)
        await settle()
        assert store.state["showing"] == ids[1]
        rotator.step(-1)
        await settle()
        rotator.step(-1)
        await settle()
        assert store.state["showing"] == ids[2]  # wraps
        rotator.show(ids[1])
        await settle()
        assert store.state["showing"] == ids[1]
        drawn = len(panel.frames)
        rotator.show(ids[1])  # already on the panel: no refresh
        await settle()
        assert len(panel.frames) == drawn
        # the interval passes
        store.state["changed"] = int(time.time()) - 61 * 60
        rotator.poke()
        await settle()
        assert store.state["showing"] == ids[2]
        # paused: nothing by itself, but a button still works
        store.set({"paused": True})
        store.state["changed"] = int(time.time()) - 61 * 60
        rotator.poke()
        await settle()
        assert store.state["showing"] == ids[2] and rotator.next_change() is None
        store.set({"paused": False})
        # deleting what is showing moves on
        store.delete([ids[2]])
        rotator.poke()
        await settle()
        assert store.state["showing"] == ids[0]
        task.cancel()

    asyncio.run(go())


def test_quiet_hours(tmp_path):
    store = Store(str(tmp_path))
    store.state["photos"] = [{"id": "a", "t": 0, "s": 1}, {"id": "b", "t": 0, "s": 1}]
    rotator = Rotator.__new__(Rotator)
    rotator.store = store
    store.set({"interval": 60, "quiet": {"from": 22 * 60, "to": 7 * 60}})
    store.state["tz"] = -480  # UTC-8
    day = 1_800_000_000 - 1_800_000_000 % 86400  # a midnight, UTC
    local = lambda hour, minute=0: day + hour * 3600 + minute * 60 + 480 * 60  # that local time, as epoch
    store.state["changed"] = local(20, 30)
    assert rotator.next_change(now=local(20, 31)) == local(21, 30)
    store.state["changed"] = local(21, 30)
    assert rotator.next_change(now=local(21, 31)) == local(31)  # 22:30 is quiet: 7:00 the next morning
    assert rotator.next_change(now=local(26)) == local(31)  # 2:00 at night
    store.state["changed"] = local(12) + 10 ** 6  # a clock that was ahead, then set right
    assert rotator.next_change(now=local(12)) == local(13)
    store.set({"quiet": {"from": 13 * 60, "to": 14 * 60}})  # a quiet hour that does not cross midnight
    assert rotator.next_change(now=local(12)) == local(14)


def test_shuffle_shows_every_photo_once_a_round(tmp_path):
    store = Store(str(tmp_path))
    store.state["photos"] = [{"id": str(n), "t": 0, "s": 1} for n in range(10)]
    store.set({"order": "shuffle"})
    rotator = Rotator.__new__(Rotator)
    rotator.store = store
    seen, showing = [], "0"
    for _ in range(9):
        showing = rotator._neighbour(showing, +1)
        seen.append(showing)
    assert sorted(seen) == [str(n) for n in range(1, 10)]


def test_a_button_by_how_long_it_is_held():
    def run(edges, until):
        """What the button asks for, with (time, pressed) edges and a look every 100 ms as the button thread does."""
        hold, asked, edges = Hold(), [], list(edges)
        for tenth in range(int(until * 10) + 1):
            now = tenth / 10
            while edges and edges[0][0] <= now:
                hold.edge(edges[0][1], edges[0][0])
                edges.pop(0)
            what = hold.tick(now)
            if what:
                asked.append(what if what in ("press", "pair") else "%s at %.1f" % (what, now))
        assert not hold.watching
        return asked

    assert run([(0, True), (0.5, False)], 3) == ["press"]
    assert run([(0, True), (2.5, False)], 5) == ["pair"]  # two seconds and let go
    assert run([(0, True), (9.5, False)], 12) == ["pair"]  # not quite ten
    assert run([(0, True), (12, False)], 14) == ["reset at 10.0"]  # without waiting for the release
    # a finger that slips for an instant has not let go
    assert run([(0, True), (4, False), (4.1, True), (12, False)], 14) == ["reset at 10.0"]
    assert run([(0, True), (1.5, False), (1.6, True), (2.5, False)], 5) == ["pair"]
    # two short presses are not one long one
    assert run([(0, True), (1.2, False), (1.7, True), (2.9, False)], 5) == ["press", "press"]


def test_a_frame_has_a_name_of_its_own(tmp_path):
    # a new frame is called inkyFrame and the end of its id, so that two side by side can be told apart
    store = Store(str(tmp_path))
    ident = store.state["id"]
    assert store.own_name == "inkyFrame " + ident[-4:].upper() and store.settings["name"] == store.own_name
    assert Phone(Service(store, FakeRotator(), lambda fragment: None)).hello()["name"] == store.own_name
    # a frame from before frames had names of their own takes its own name at the next start
    store.state["settings"] = {"name": "inkyFrame", "interval": 30}
    store.save()
    again = Store(str(tmp_path))
    assert again.settings["name"] == again.own_name == store.own_name and again.settings["interval"] == 30
    # one that was given a name keeps it, and still advertises under its own
    again.set({"name": "Hall"})
    assert Store(str(tmp_path)).settings["name"] == "Hall" and Store(str(tmp_path)).own_name == store.own_name


def test_reset_leaves_a_new_frame(frame):
    phone = Phone(frame)
    phone.hello()
    frame.open_pairing()
    assert phone.pair()["ok"]
    assert phone.upload(picture(3))["ok"] and phone.upload(picture(4))["ok"]
    assert phone.ask("set", hang="portrait", name="Hall", interval=30, order="shuffle")["ok"]
    store, ident = frame.store, frame.store.state["id"]
    assert len(os.listdir(store.photos_dir)) == 2
    frame.open_pairing()
    frame.rotator.calls.clear()

    frame.reset()
    assert store.state["phones"] == [] and store.ids() == [] and os.listdir(store.photos_dir) == []
    assert store.state["id"] == ident and store.state["showing"] is None
    assert store.settings == {**store.settings, "hang": "portrait", "name": "inkyFrame " + ident[-4:].upper(),
                              "interval": 60, "order": "sequence"}
    assert not frame.pairing_open() and frame.rotator.calls == ["poke"]
    assert phone.ask("status")["ok"] is False  # the phone it knew is a stranger now
    again = Store(store.root)  # and it stays that way after a restart
    assert again.state["phones"] == [] and again.ids() == [] and again.settings["hang"] == "portrait"
    # pairing from the beginning works
    fresh = Phone(frame)
    fresh.hello()
    frame.open_pairing()
    assert fresh.pair()["ok"] and fresh.ask("status")["r"]["photos"] == 0


def test_an_empty_frame_says_what_to_do(tmp_path, monkeypatch):
    said = []
    monkeypatch.setattr(panels, "notice", lambda lines, hang: said.append((lines[0], hang)) or bytes(8))
    monkeypatch.setattr(panels, "pairing", lambda tag: said.append(("Ready to pair", tag)) or bytes(8))

    async def go():
        store = Store(str(tmp_path))
        rotator = Rotator(store, Panel())
        task = asyncio.create_task(rotator.run())

        async def settle():
            for _ in range(200):
                await asyncio.sleep(0.01)
                if rotator._want is None and not rotator._wake.is_set():
                    await asyncio.sleep(0.05)
                    return

        await settle()
        assert said == [("Ready to pair", store.tag)]   # upright whatever the settings say, with the frame's name
        rotator.poke()  # nothing changed: the panel is not drawn again
        await settle()
        assert len(said) == 1
        store.add_phone("ab" * 8, "cd" * 32, "Test phone")
        rotator.poke()
        await settle()
        assert said[-1] == ("No photos yet", "landscape")
        ident = store.add(picture(5))[0]
        rotator.poke()
        await settle()
        assert store.state["showing"] == ident
        store.set({"hang": "portrait"})
        store.reset()
        rotator.poke()
        await settle()
        assert said[-1] == ("Ready to pair", store.tag) and len(said) == 3 and store.state["showing"] is None
        task.cancel()

    asyncio.run(go())


def test_the_pairing_screen_is_upright_and_names_the_frame():
    raw = panels.pairing("336E")
    assert len(raw) == photo.FRAME_BYTES and raw != panels.pairing("336F")
    upright = photo.inks_from_frame(raw)[::-1].T   # undoes the quarter turn onto the panel
    assert upright.shape == (1600, 1200) and set(numpy.unique(upright).tolist()) == {0, 1}
    image, (x, y, before, high, widths) = panels.pairing_image("336E")
    assert image.size == (1200, 1600) and len(widths) == 4
    name = upright[y:y + high]
    # the name stands in the middle of its line, with nothing beside it, and no line is cut off at the sides
    assert (name[:, :x] == 1).all() and (name[:, x + before + sum(widths):] == 1).all() and (name == 0).any()
    assert abs(x - (1200 - x - before - sum(widths))) <= 1
    assert (upright[:, :20] == 1).all() and (upright[:, -20:] == 1).all()
    # a frame without a name to show (it cannot happen, an id always ends in four of these) still draws
    assert len(panels.pairing("")) == photo.FRAME_BYTES


def test_notice_is_a_valid_frame():
    for hang in ("landscape", "portrait"):
        raw = panels.notice(["No photos yet", "second line"], hang)
        assert len(raw) == photo.FRAME_BYTES
    upright = photo.image_from_frame(panels.notice(["No photos yet"], "portrait"))
    assert upright.size == (1600, 1200)


def test_hotspot_http(tmp_path, unused_tcp_port=None):
    import socket

    import aiohttp

    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]

    async def go():
        store = Store(str(tmp_path))
        hotspot = Hotspot(fake_port=port)
        service = Service(store, FakeRotator(), lambda fragment: None, hotspot)
        hotspot.service = service
        phone = paired(service)
        details = phone.ask("hotspot_on")["r"]
        assert details["ssid"].startswith("inkyFrame-") and details["psk"] == "" and len(details["token"]) == 32
        assert phone.ask("status")["r"]["hotspot"] == "starting"
        for _ in range(100):
            await asyncio.sleep(0.02)
            if hotspot.state == "on":
                break
        assert phone.ask("status")["r"]["hotspot"] == "on"
        data = picture(9)
        async with aiohttp.ClientSession() as http:
            async with http.get(details["url"] + "/ping") as answer:
                assert answer.status == 200
            async with http.put(details["url"] + "/photo", data=data, headers={"X-Frame-Token": "wrong"}) as answer:
                assert answer.status == 403
            headers = {"X-Frame-Token": details["token"]}
            async with http.put(details["url"] + "/photo", data=data, headers=headers) as answer:
                assert answer.status == 200 and await answer.json() == {"id": photo.photo_id(data), "have": False}
            async with http.put(details["url"] + "/photo", data=data, headers=headers) as answer:
                assert (await answer.json())["have"] is True
            async with http.put(details["url"] + "/photo", data=b"junk", headers=headers) as answer:
                assert answer.status == 400 and (await answer.json()) == {"e": "bad_photo"}
            async with http.get(details["url"] + "/photo/" + photo.photo_id(data), headers=headers) as answer:
                assert answer.status == 200 and await answer.read() == data
            async with http.get(details["url"] + "/photo/" + photo.photo_id(data)) as answer:
                assert answer.status == 403
            async with http.get(details["url"] + "/photo/" + "0" * 16, headers=headers) as answer:
                assert answer.status == 404
        assert store.ids() == [photo.photo_id(data)]
        assert phone.ask("hotspot_off")["ok"]
        await asyncio.sleep(0.1)
        assert hotspot.state == "off"

    asyncio.run(go())
