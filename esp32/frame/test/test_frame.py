"""The ESP32 frame's logic, built for this computer (bridge.cpp), held to what the Raspberry Pi version does: the same
phone, the same photo files, the same answers.  Run from the repository:  python -m pytest esp32/frame/test"""

import base64
import hashlib
import json
import os
import struct
import subprocess
import sys
import zlib

import numpy
import pytest
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey, X25519PublicKey
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from cryptography.hazmat.primitives.kdf.hkdf import HKDF
from cryptography.hazmat.primitives.serialization import Encoding, PublicFormat

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "..", "pi"))

from inkyframe import panel as panels  # noqa: E402
from inkyframe import photo  # noqa: E402

FIRST, LAST, ENCRYPTED = 0x01, 0x02, 0x04
BRIDGE = os.environ.get("BRIDGE", "/tmp/inkyframe-bridge")


@pytest.fixture(scope="session", autouse=True)
def built():
    subprocess.run(["make", "-s", "OUT=" + BRIDGE], cwd=HERE, check=True)


def picture(seed):
    rng = numpy.random.default_rng(seed)
    inks = numpy.array(photo.INKS, dtype=numpy.uint8)[rng.integers(0, 6, (12, 16))]
    return photo.build(numpy.kron(inks, numpy.ones((100, 100), dtype=numpy.uint8)))


class Frame:
    def __init__(self, root):
        self.root = root
        self.proc = subprocess.Popen([BRIDGE, root], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True,
                                     env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
        self.send = None  # set by Phone
        self.clock_set = []

    def cmd(self, line):
        self.proc.stdin.write(line + "\n")
        self.proc.stdin.flush()
        out = []
        while True:
            got = self.proc.stdout.readline()
            assert got, "the bridge stopped"
            got = got.rstrip("\n")
            if got == ".":
                return out
            if got.startswith("F "):
                self.send(bytes.fromhex(got[2:]))
            elif got.startswith("CLOCK "):
                self.clock_set.append(int(got[6:]))
            else:
                out.append(got)

    def on_rx(self, data):
        return self.cmd("R " + data.hex())

    def on_data(self, data):
        return self.cmd("D " + data.hex())

    def open_pairing(self):
        self.cmd("P")

    def state(self):
        return json.loads(self.cmd("L")[0][2:])

    def draw(self):
        return self.cmd("J")[0][2:]

    def close(self):
        self.proc.stdin.close()
        assert self.proc.wait() == 0


@pytest.fixture
def frame(tmp_path):
    f = Frame(str(tmp_path))
    f.send = lambda fragment: None
    yield f
    f.close()


class Phone:
    """What the app does, in a few lines (as pi/tests/test_frame.py)."""

    def __init__(self, frame, mtu=64):
        self.frame, self.mtu = frame, mtu
        self.inbox, self.parts = [], bytearray()
        self.key = self.kid = self.session = self.frame_id = None
        self.n = 0
        frame.send = self.receive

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
            self.frame.on_rx(bytes([mark]) + body[start:start + room])

    def plain(self, command, **args):
        self.send(json.dumps({"i": 1, "c": command, "a": args}).encode(), False)
        return self.inbox.pop()[0]

    def ask(self, command, blob=False, **args):
        self.n += 1
        self.send(json.dumps({"i": self.n, "c": command, "a": args, "s": self.session, "n": self.n}).encode(), True)
        reply, data = self.inbox.pop()
        assert reply["i"] == self.n or reply.get("e") == "unpaired"
        return (reply, data) if blob else reply

    def hello(self):
        reply = self.plain("hello", mtu=self.mtu)
        self.session, self.n, self.frame_id = reply["r"]["s"], 0, reply["r"]["id"]
        return reply["r"]

    def pair(self):
        mine = X25519PrivateKey.generate()
        public = base64.b64encode(mine.public_key().public_bytes(Encoding.Raw, PublicFormat.Raw)).decode()
        reply = self.plain("pair", pub=public, name="Test phone")
        if reply["ok"]:
            theirs = X25519PublicKey.from_public_bytes(base64.b64decode(reply["r"]["pub"]))
            self.key = HKDF(hashes.SHA256(), 32, self.frame_id.encode(), b"inkyFrame pair 1").derive(mine.exchange(theirs))
            self.kid = reply["r"]["kid"]
        return reply

    def upload(self, data, chunk=180):
        reply = self.ask("put_begin", size=len(data), sha=hashlib.sha256(data).hexdigest())
        if not reply["ok"] or reply["r"]["have"]:
            return reply
        for offset in range(0, len(data), chunk):
            self.frame.on_data(struct.pack("<I", offset) + data[offset:offset + chunk])
        return self.ask("put_end")


def paired(frame, mtu=64):
    phone = Phone(frame, mtu)
    frame.open_pairing()
    phone.hello()
    assert phone.pair()["ok"]
    return phone


def test_hello_says_esp32(frame):
    reply = Phone(frame).hello()
    assert reply["proto"] == 1 and reply["hw"] == "esp32"
    assert len(reply["id"]) == 12 and len(reply["s"]) == 16 and reply["pairing"] is False
    # a new frame is called inkyFrame and the end of its id, so that two side by side can be told apart
    assert reply["name"] == "inkyFrame " + reply["id"][-4:].upper()
    assert frame.state()["settings"]["name"] == reply["name"]


def test_a_frame_has_a_name_of_its_own(tmp_path):
    # a frame from before frames had names of their own takes its own name at the next start
    with open(os.path.join(str(tmp_path), "state.json"), "w") as handle:
        json.dump({"id": "1f0f6a16336e", "settings": {"name": "inkyFrame", "interval": 30}}, handle)
    frame = Frame(str(tmp_path))
    frame.send = lambda fragment: None
    try:
        assert Phone(frame).hello()["name"] == "inkyFrame 336E"
        assert frame.state()["settings"] == {**frame.state()["settings"], "name": "inkyFrame 336E", "interval": 30}
        # one that was given a name keeps it
        phone = paired(frame)
        assert phone.ask("set", name="Hall")["ok"]
        frame.cmd("X")
        assert Phone(frame).hello()["name"] == "Hall" and frame.state()["id"] == "1f0f6a16336e"
    finally:
        frame.close()


def test_pairing_needs_the_button(frame):
    phone = Phone(frame)
    phone.hello()
    assert phone.pair() == {"i": 1, "ok": False, "e": "pairing_closed"}
    frame.open_pairing()
    assert phone.hello()["pairing"] is True
    assert phone.pair()["ok"]
    assert phone.hello()["pairing"] is False  # one phone per press
    assert phone.ask("status")["r"]["photos"] == 0
    # the window closes by itself after two minutes
    frame.open_pairing()
    frame.cmd("M %d" % (1000 + 121000))
    assert phone.hello()["pairing"] is False


def test_unpaired_and_replayed_requests_are_refused(frame):
    phone = paired(frame)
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
    stranger.send(b"not json", False)
    assert stranger.inbox.pop()[0] == {"i": None, "ok": False, "e": "bad_request"}


def test_upload_list_thumb_get_delete(frame, tmp_path):
    phone = paired(frame)
    first, second = picture(3), picture(4)
    reply = phone.upload(first)
    assert reply["ok"] and reply["r"] == {"id": photo.photo_id(first), "photos": 1, "have": False}
    assert phone.upload(first)["r"]["have"] is True
    assert phone.upload(second)["r"]["photos"] == 2
    listed = phone.ask("list")["r"]
    assert [p["id"] for p in listed["photos"]] == [photo.photo_id(first), photo.photo_id(second)]
    assert listed["photos"][0]["s"] == len(first)
    assert listed["total"] == 2 and listed["more"] is False
    reply, blob = phone.ask("thumb", blob=True, id=photo.photo_id(first))
    assert reply["ok"] and blob == photo.thumbnail(first)
    assert phone.ask("thumb", id="0" * 16)["e"] == "not_found"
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
    assert phone.ask("show", id=photo.photo_id(second))["r"] == {"showing": photo.photo_id(second)}
    assert phone.ask("delete", ids=[photo.photo_id(first), "nope"])["r"]["deleted"] == 1
    path = os.path.join(str(tmp_path), "photos", photo.photo_id(first) + ".ifp")
    assert not os.path.exists(path)
    # kept across a restart, and a file put there by hand is taken in, junk is not
    with open(path, "wb") as handle:
        handle.write(first)
    with open(os.path.join(str(tmp_path), "photos", "f" * 16 + ".ifp"), "wb") as handle:
        handle.write(b"junk")
    frame.cmd("X")
    state = frame.state()
    assert [p["id"] for p in state["photos"]] == [photo.photo_id(second), photo.photo_id(first)]
    assert not os.path.exists(os.path.join(str(tmp_path), "photos", "f" * 16 + ".ifp"))
    assert state["phones"][0]["kid"] == phone.kid and state["phones"][0]["name"] == "Test phone"


def test_hotspot_upload_is_the_same_check(frame):
    data = picture(9)
    assert frame.cmd("K " + data.hex()) == ["K ok %s 0" % photo.photo_id(data)]
    assert frame.cmd("K " + data.hex()) == ["K ok %s 1" % photo.photo_id(data)]
    assert frame.cmd("K " + (b"IFP1" + bytes(200)).hex()) == ["K err bad_photo"]
    phone = paired(frame)
    details = phone.ask("hotspot_on")["r"]
    assert details["ssid"] and details["psk"] == "" and details["token"] and details["idle"] == 180
    assert phone.ask("status")["r"]["hotspot"] == "on"
    assert phone.ask("hotspot_off")["ok"]
    assert phone.ask("status")["r"]["hotspot"] == "off"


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
    assert phone.upload(b"IFP1" + bytes(200))["e"] == "bad_photo"
    assert phone.ask("put_begin", size=10 ** 8, sha=sha)["e"] == "bad_size"
    assert phone.ask("put_end")["e"] == "bad_request"
    # a frame stream with one value that is no ink, and one with a byte too many after the stream
    inks = numpy.ones((1200, 1600), dtype=numpy.uint8)
    inks[5, 5] = 4
    for raw, tail in ((photo.frame_from_inks(inks), b""), (photo.frame_from_inks(inks * 0 + 1), b"\x00")):
        packer = zlib.compressobj(6, zlib.DEFLATED, -15)
        deflated = packer.compress(raw) + packer.flush() + tail
        bad = photo.MAGIC + struct.pack("<HHII", 1600, 1200, 0, len(deflated)) + deflated
        assert phone.upload(bad)["e"] == "bad_photo"
    assert frame.state()["photos"] == []


def test_settings_and_time(frame):
    phone = paired(frame)
    assert phone.ask("status")["r"]["clock"] is False
    assert phone.ask("time", t=1_800_000_500, tz=-480)["ok"]
    assert frame.clock_set == [1_800_000_500] and frame.state()["tz"] == -480
    assert phone.ask("time", t=1_800_000_501.5, tz=-480)["ok"]
    assert frame.clock_set == [1_800_000_500]  # within two seconds: left alone
    assert phone.ask("status")["r"]["clock"] is True
    assert phone.ask("time", t=1, tz=1000)["e"] == "bad_request"
    reply = phone.ask("set", interval=30, order="shuffle", quiet={"from": 1320, "to": 420}, hang="portrait",
                      name="  Hallway  ")
    assert reply["r"] == {"name": "Hallway", "interval": 30, "order": "shuffle",
                          "quiet": {"from": 1320, "to": 420}, "hang": "portrait", "paused": False,
                          "battery_text": False}
    assert phone.ask("set", battery_text=True)["r"]["battery_text"] is True
    assert phone.ask("settings")["r"]["battery_text"] is True
    assert phone.ask("set", battery_text="yes")["e"] == "bad_request"
    assert phone.ask("set", hang="portrait-left")["e"] == "bad_request"
    assert phone.ask("set", interval=1)["e"] == "bad_request"
    assert phone.ask("set", interval=30.0)["e"] == "bad_request"
    assert phone.ask("set", colour="red")["e"] == "bad_request"
    assert phone.ask("set", quiet={"from": 10, "to": 10})["e"] == "bad_request"
    assert phone.ask("set", name="x" * 50, paused=True)["r"]["name"] == "x" * 40
    assert phone.ask("set", quiet=None)["r"]["quiet"] is None
    status = phone.ask("status")["r"]
    assert status["paused"] is True and status["next"] is None and status["battery"] is None
    assert status["max"] == 2 * 1024 * 1024 and status["showing"] is None
    assert phone.ask("settings")["r"]["interval"] == 30
    assert phone.ask("unpair")["ok"]
    assert phone.ask("status")["e"] == "unpaired"


def test_small_mtu_and_long_list(frame):
    phone = paired(frame, mtu=23)
    data = picture(11)
    assert frame.cmd("K " + data.hex())[0].startswith("K ok")
    assert phone.ask("list")["r"]["total"] == 1
    reply, blob = phone.ask("thumb", blob=True, id=photo.photo_id(data))
    assert blob == photo.thumbnail(data)
    phone.mtu = 600
    phone.hello()
    assert phone.ask("status")["ok"]  # the frame keeps to 512


def test_one_button_by_how_long_it_is_held(frame):
    def run(edges, until):
        """What the button asks for, with (ms, pressed) edges and a look every 100 ms, as main.cpp's loop."""
        return frame.cmd("H " + " ".join("%d:%d" % (ms, pressed) for ms, pressed in edges) + " %d" % until)

    assert run([(0, 1), (500, 0)], 3000) == ["A press 800"]  # known once it has been up for 0.3 s
    assert run([(0, 1), (1900, 0)], 3000) == ["A press 2200"]
    assert run([(0, 1), (2500, 0)], 5000) == ["A pair 2800"]  # two seconds and let go
    assert run([(0, 1), (9500, 0)], 12000) == ["A pair 9800"]  # not quite ten
    assert run([(0, 1), (12000, 0)], 14000) == ["A reset 10000"]  # without waiting for the release
    assert run([(0, 1), (1500, 0), (1600, 1), (2600, 0)], 5000) == ["A pair 2900"]  # a finger that slipped
    assert run([(0, 1), (300, 0), (1000, 1), (1200, 0)], 3000) == ["A press 600", "A press 1500"]  # two presses
    # the press that woke a sleeping frame began before the program's clock did (main.cpp sets it 300 ms back)
    assert frame.cmd("H back:300 1600:0 3000") == ["A press 1900"]
    assert frame.cmd("H back:300 1800:0 3000") == ["A pair 2100"]  # a sleeping frame is woken and paired in one hold
    assert frame.cmd("H back:300 12000") == ["A reset 9700"]


def test_reset_keeps_how_it_hangs(frame):
    phone = paired(frame)
    phone.ask("set", hang="portrait", name="Hall")
    assert frame.cmd("K " + picture(12).hex())[0].startswith("K ok")
    frame.cmd("W")
    state = frame.state()
    assert state["phones"] == [] and state["photos"] == []
    assert state["settings"]["hang"] == "portrait"
    assert state["settings"]["name"] == "inkyFrame " + state["id"][-4:].upper()   # its own name again, not Hall
    assert os.listdir(os.path.join(frame.root, "photos")) == []


def test_rotation(frame):
    phone = paired(frame)
    assert frame.draw() == "NOTICE photos landscape"
    assert frame.draw() == "NONE"
    ids = []
    for n in (6, 7, 8):
        data = picture(n)
        frame.cmd("K " + data.hex())
        ids.append(photo.photo_id(data))
    first = frame.draw().split()
    assert first[:2] == ["PHOTO", ids[0]]
    with open(os.path.join(frame.root, "photos", ids[0] + ".ifp"), "rb") as handle:
        assert first[2] == hashlib.sha256(photo.frame(handle.read())).hexdigest()  # the very bytes the Pi draws
    assert frame.draw() == "NONE"
    phone.ask("next")
    assert frame.draw().split()[1] == ids[1]
    phone.ask("prev")
    frame.draw()
    phone.ask("prev")
    assert frame.draw().split()[1] == ids[2]  # wraps
    phone.ask("show", id=ids[1])
    assert frame.draw().split()[1] == ids[1]
    phone.ask("show", id=ids[1])
    assert frame.draw() == "NONE"  # already on the panel
    # the interval passes
    now = 1_800_000_000
    frame.cmd("C %d" % (now - 61 * 60))
    assert frame.draw().split()[1] == ids[2]
    assert int(frame.cmd("N")[0][2:]) == now + 60 * 60
    # paused: nothing by itself, but a button still works
    phone.ask("set", paused=True)
    frame.cmd("C %d" % (now - 61 * 60))
    assert frame.draw() == "NONE" and frame.cmd("N") == ["N -1"]
    phone.ask("set", paused=False)
    # deleting what is showing moves on
    phone.ask("delete", ids=[ids[2]])
    assert frame.draw().split()[1] == ids[0]
    # the last one gone: the notice again, upright when the frame hangs upright
    phone.ask("set", hang="portrait")
    phone.ask("delete", ids=ids)
    assert frame.draw() == "NOTICE photos portrait"
    phone.ask("unpair")
    assert frame.draw() == "NOTICE pair portrait"


def test_quiet_hours(frame):
    for n in (1, 2):
        frame.cmd("K " + picture(n).hex())
    frame.cmd('G {"interval": 60, "quiet": {"from": 1320, "to": 420}}')
    frame.cmd("Z -480")
    day = 1_800_000_000 - 1_800_000_000 % 86400

    def local(hour, minute=0):
        return day + hour * 3600 + minute * 60 + 480 * 60

    def next_change(now):
        frame.cmd("T %d" % now)
        return int(frame.cmd("N")[0][2:])

    frame.cmd("C %d" % local(20, 30))
    assert next_change(local(20, 31)) == local(21, 30)
    frame.cmd("C %d" % local(21, 30))
    assert next_change(local(21, 31)) == local(31)
    assert next_change(local(26)) == local(31)
    frame.cmd("C %d" % (local(12) + 10 ** 6))
    assert next_change(local(12)) == local(13)
    frame.cmd('G {"quiet": {"from": 780, "to": 840}}')
    assert next_change(local(12)) == local(14)


def test_shuffle_shows_every_photo_once_a_round(frame):
    ids = []
    for n in range(6):
        data = picture(20 + n)
        frame.cmd("K " + data.hex())
        ids.append(photo.photo_id(data))
    assert frame.cmd('G {"order": "shuffle", "interval": 5}') == ["G ok"]
    frame.draw()
    now = 1_800_000_000
    seen = []
    for _ in range(10):
        now += 6 * 60
        frame.cmd("T %d" % now)
        seen.append(frame.draw().split()[1])
    assert sorted(seen[:5]) == sorted(set(seen[:5])) and len(set(seen[:5])) == 5
    assert all(a != b for a, b in zip(seen, seen[1:]))


def test_notice_screens_are_the_pi_ones(frame):
    lines = ["No photos yet", "Add photos in the inkyFrame app", "on your iPhone or iPad"]
    raw = panels.notice(lines, "portrait")
    packer = zlib.compressobj(9, zlib.DEFLATED, -15)
    stream = packer.compress(raw) + packer.flush()
    assert frame.cmd("I " + stream.hex()) == ["I " + hashlib.sha256(raw).hexdigest()]
    for upright, hang in ((1, "portrait"), (0, "landscape")):
        assert frame.cmd("U %d" % upright) == ["U " + hashlib.sha256(panels.notice(lines, hang)).hexdigest()]


def test_the_pairing_screen_is_upright_and_names_the_frame(frame):
    # dot for dot what the Pi version draws, whatever the four characters at the end of the name are
    own = frame.state()["id"][-4:].upper()
    assert frame.cmd("Q") == ["Q " + hashlib.sha256(panels.pairing(own)).hexdigest()]
    for tag in ("0123", "4567", "89AB", "CDEF", "D0CB", "1111", "FE1C"):
        assert frame.cmd("Q " + tag) == ["Q " + hashlib.sha256(panels.pairing(tag)).hexdigest()], tag
    # the name really is on it, upright, under the title
    upright = photo.inks_from_frame(panels.pairing(own))[::-1].T
    bare = photo.inks_from_frame(panels._finish(panels.pairing_image(None)[0], True))[::-1].T
    rows = numpy.flatnonzero((upright != bare).any(axis=1))
    assert upright.shape == (1600, 1200) and 600 < rows.min() and rows.max() < 740
    # a new frame lies as far as its settings go, and still asks to be paired upright; drawn once
    assert frame.state()["settings"]["hang"] == "landscape"
    assert frame.draw() == "NOTICE pair portrait" and frame.draw() == "NONE"


def test_battery_level_in_small_print_sits_in_the_same_corner(frame):
    dots = {"1": 10, "8": 17, "6": 15, "4": 14, "0": 19, "%": 13}  # dots lit in each glyph, five by seven

    def upright(portrait, percent, beside):
        raw = bytes.fromhex(frame.cmd("B %d %d %d" % (portrait, percent, beside))[0][2:])
        inks = photo.inks_from_frame(raw)
        return numpy.rot90(inks, -1) if portrait else inks

    for portrait in (False, True):
        for percent, text in ((8, "8%"), (64, "64%"), (100, "100%")):
            inks = upright(portrait, percent, 0)
            height, width = inks.shape
            ys, xs = numpy.nonzero(inks == 0)
            assert len(ys) == 4 * sum(dots[ch] for ch in text)  # each dot two by two
            assert width - 80 < xs.min() and xs.max() < width - 20
            assert height - 45 < ys.min() and ys.max() < height - 20
            assert ys.max() - ys.min() + 1 == 14  # very small: 14 of the panel's 1200 or 1600 lines
            assert set(numpy.unique(inks)) == {0, 1}
        # with the red battery: the print moves to its left, and neither covers the other
        inks = upright(portrait, 14, 1)
        height, width = inks.shape
        _, black = numpy.nonzero(inks == 0)
        _, red = numpy.nonzero(inks == 3)
        assert len(black) == 4 * (dots["1"] + dots["4"] + dots["%"]) and len(red) > 200
        assert black.max() < red.min() and width - 100 < red.min()


def test_low_battery_mark_sits_bottom_right_as_the_frame_hangs(frame):
    for portrait in (False, True):
        raw = bytes.fromhex(frame.cmd("O %d" % portrait)[0][2:])
        inks = photo.inks_from_frame(raw)  # the picture as the panel lies, 1200 rows of 1600
        if portrait:
            inks = numpy.rot90(inks, -1)  # back upright: panel.notice turns upright pictures 90 degrees anticlockwise
        height, width = inks.shape
        assert (height, width) == ((1600, 1200) if portrait else (1200, 1600))
        ys, xs = numpy.nonzero(inks == 3)
        assert len(ys) > 200
        assert width - 100 < xs.min() and xs.max() < width - 20  # the right edge, inside the margin
        assert height - 66 < ys.min() and ys.max() < height - 20  # the bottom edge
        assert set(numpy.unique(inks)) == {1, 3}


def test_redraw_draws_the_same_photo_again(frame):
    data = picture(30)
    frame.cmd("K " + data.hex())
    assert frame.draw().startswith("PHOTO " + photo.photo_id(data))
    assert frame.draw() == "NONE"
    frame.cmd("Y")
    assert frame.draw().startswith("PHOTO " + photo.photo_id(data))


def test_a_frame_that_slept_draws_only_when_a_change_is_due(frame):
    ids = []
    for n in (31, 32):
        data = picture(n)
        frame.cmd("K " + data.hex())
        ids.append(photo.photo_id(data))
    assert frame.draw().split()[1] == ids[0]
    now = 1_800_000_000
    frame.cmd("S")  # asleep and awake again before the hour is over: the panel is right as it is
    assert frame.draw() == "NONE"
    assert int(frame.cmd("N")[0][2:]) == now + 60 * 60
    frame.cmd("T %d" % (now + 60 * 60 + 1))
    frame.cmd("S")  # woken by the clock when the change is due
    assert frame.draw().split()[1] == ids[1]
    frame.cmd("S")
    assert frame.draw() == "NONE"
    frame.cmd("X")  # a start from nothing does not know what the panel shows
    assert frame.draw().split()[1] == ids[1]


def test_a_lost_clock_neither_stops_the_changes_nor_makes_one_when_it_is_set(frame):
    phone = paired(frame)
    ids = []
    for n in (33, 34):
        data = picture(n)
        frame.cmd("K " + data.hex())
        ids.append(photo.photo_id(data))
    assert frame.draw().split()[1] == ids[0]  # changed at 1,800,000,000
    frame.cmd("T 5000")  # the power was cut: the clock starts over
    assert frame.draw() == "NONE"
    assert int(frame.cmd("N")[0][2:]) == 5000 + 60 * 60
    frame.cmd("T %d" % (5000 + 30 * 60))  # half an hour on, a phone sets the clock
    assert phone.ask("time", t=1_800_500_000, tz=0)["ok"]
    assert frame.draw() == "NONE"  # no change because of it
    assert int(frame.cmd("N")[0][2:]) == 1_800_500_000 + 30 * 60  # the other half hour is still to come
    frame.cmd("T %d" % (1_800_500_000 + 30 * 60 + 1))
    assert frame.draw().split()[1] == ids[1]
