"""The frame's side of docs/PROTOCOL.md, without the radio: bytes in from RX and DATA, fragments out to TX."""

import base64
import hashlib
import json
import logging
import os
import secrets
import struct
import time

from cryptography.exceptions import InvalidTag
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey, X25519PublicKey
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from cryptography.hazmat.primitives.kdf.hkdf import HKDF
from cryptography.hazmat.primitives.serialization import Encoding, PublicFormat

from . import __version__, photo
from .store import Full

log = logging.getLogger("inkyframe.service")

FIRST, LAST, ENCRYPTED = 0x01, 0x02, 0x04
MESSAGE_MAX = 16384
PAIRING_SECONDS = 120
LIST_PAGE = 50
GET_PIECE = 12000  # of a photo file per `get`, which leaves room in a message for the rest


class Refused(Exception):
    def __init__(self, code):
        super().__init__(code)
        self.code = code


class Service:
    def __init__(self, store, rotator, send, hotspot=None, set_clock=None, hw="pi"):
        self.store = store
        self.rotator = rotator
        self.send = send  # send(fragment: bytes), to TX
        self.hotspot = hotspot
        self.set_clock = set_clock
        self.hw = hw
        self.mtu = 20
        self.session = secrets.token_hex(8)
        self.last_n = {}  # kid -> last counter accepted in this session
        self.pairing_until = 0.0
        self.clock_set = False
        self._incoming = None  # (flags, bytearray) of the message being joined
        self._upload = None  # {"size", "sha", "data": bytearray, "broken": bool}

    # pairing window, from the button

    def open_pairing(self):
        self.pairing_until = time.monotonic() + PAIRING_SECONDS
        log.info("pairing open for %d seconds", PAIRING_SECONDS)

    def pairing_open(self):
        return time.monotonic() < self.pairing_until

    def reset(self):
        """Button A (or D) held ten seconds: the frame as it was new, and the panel says how to pair."""
        self.pairing_until = 0.0
        self.session = secrets.token_hex(8)
        self.last_n = {}
        self._upload = None
        if self.hotspot is not None:
            self.hotspot.stop()
        self.store.reset()
        self.rotator.poke()

    # bytes from the phone

    def on_rx(self, data):
        if not data:
            return
        flags, part = data[0], bytes(data[1:])
        if flags & FIRST:
            self._incoming = (flags, bytearray())
        if self._incoming is None:
            return
        self._incoming[1].extend(part)
        if len(self._incoming[1]) > MESSAGE_MAX:
            self._incoming = None
            return
        if flags & LAST:
            first_flags, body = self._incoming
            self._incoming = None
            self._message(bytes(body), bool(first_flags & ENCRYPTED))

    def on_data(self, data):
        upload = self._upload
        if upload is None or len(data) < 4:
            return
        (offset,) = struct.unpack_from("<I", data)
        if offset != len(upload["data"]) or offset + len(data) - 4 > upload["size"]:
            upload["broken"] = True
            return
        upload["data"].extend(data[4:])

    # one message

    def _message(self, body, encrypted):
        key = kid = None
        if encrypted:
            if len(body) < 4 + 12 + 16:
                return
            kid = body[:4].hex()
            phone = self.store.phone(kid)
            if phone is None:
                self._reply({"i": None, "ok": False, "e": "unpaired"})
                return
            key = bytes.fromhex(phone["key"])
            try:
                body = AESGCM(key).decrypt(body[4:16], body[16:], b"Q")
            except InvalidTag:
                self._reply({"i": None, "ok": False, "e": "unpaired"})
                return
        try:
            request = json.loads(body.decode("utf-8"))
            ident, command, args = request.get("i"), request["c"], request.get("a") or {}
            if not isinstance(command, str) or not isinstance(args, dict):
                raise ValueError
        except (ValueError, KeyError, AttributeError):
            self._reply({"i": None, "ok": False, "e": "bad_request"}, key, kid)
            return
        blob = None
        try:
            if encrypted:
                count = request.get("n")
                if request.get("s") != self.session or not isinstance(count, int) or count <= self.last_n.get(kid, 0):
                    raise Refused("stale")
                self.last_n[kid] = count
                handler = getattr(self, "_do_" + command, None)
            else:
                handler = {"hello": self._hello, "pair": self._pair}.get(command)
            if handler is None:
                raise Refused("bad_request" if encrypted else "unpaired")
            result = handler(args, kid) if encrypted else handler(args)
            if isinstance(result, tuple):
                result, blob = result
            reply = {"i": ident, "ok": True, "r": result}
        except Refused as refused:
            reply = {"i": ident, "ok": False, "e": refused.code}
        except (KeyError, TypeError, ValueError):
            reply = {"i": ident, "ok": False, "e": "bad_request"}
        except Exception:
            log.exception("command %s failed", command)
            reply = {"i": ident, "ok": False, "e": "failed"}
        self._reply(reply, key, kid, blob)

    def _reply(self, reply, key=None, kid=None, blob=None):
        body = json.dumps(reply, separators=(",", ":")).encode("utf-8")
        if blob is not None:
            body += b"\x00" + blob
        flags = 0
        if key is not None:
            nonce = os.urandom(12)
            body = bytes.fromhex(kid) + nonce + AESGCM(key).encrypt(nonce, body, b"R")
            flags = ENCRYPTED
        room = max(1, self.mtu - 1)
        for start in range(0, len(body), room):
            part = body[start:start + room]
            mark = flags | (FIRST if start == 0 else 0) | (LAST if start + room >= len(body) else 0)
            self.send(bytes([mark]) + part)

    # in the clear

    def _hello(self, args):
        mtu = args.get("mtu", 20)
        self.mtu = max(20, min(int(mtu), 512))
        self.session = secrets.token_hex(8)
        self.last_n = {}
        self._upload = None
        return {"proto": 1, "id": self.store.state["id"], "name": self.store.settings["name"], "hw": self.hw,
                "version": __version__, "pairing": self.pairing_open(), "s": self.session}

    def _pair(self, args):
        if not self.pairing_open():
            raise Refused("pairing_closed")
        theirs = X25519PublicKey.from_public_bytes(base64.b64decode(args["pub"]))
        mine = X25519PrivateKey.generate()
        key = HKDF(hashes.SHA256(), 32, self.store.state["id"].encode("utf-8"), b"inkyFrame pair 1").derive(
            mine.exchange(theirs))
        kid = secrets.token_hex(4)
        self.store.add_phone(kid, key.hex(), args.get("name") or "iPhone")
        self.pairing_until = 0.0
        log.info("paired with %s", args.get("name"))
        self.rotator.poke()  # a frame without photos no longer has to say how to pair
        public = mine.public_key().public_bytes(Encoding.Raw, PublicFormat.Raw)
        return {"pub": base64.b64encode(public).decode("ascii"), "kid": kid}

    # encrypted

    def _do_status(self, args, kid):
        settings = self.store.settings
        due = self.rotator.next_change()
        return {"name": settings["name"], "photos": len(self.store.ids()), "free": self.store.free(),
                "showing": self.store.state["showing"], "paused": settings["paused"],
                "next": None if due is None else int(due), "clock": self.clock_set,
                "hotspot": self.hotspot.state if self.hotspot else "off", "battery": None, "max": photo.FILE_MAX}

    def _do_time(self, args, kid):
        seconds, zone = args["t"], args.get("tz", 0)
        if not isinstance(seconds, (int, float)) or not isinstance(zone, int) or abs(zone) > 14 * 60:
            raise ValueError
        if self.set_clock and abs(time.time() - seconds) > 2:
            self.set_clock(seconds)
        self.clock_set = True
        self.store.state["tz"] = zone
        self.store.save()
        self.rotator.poke()
        return {}

    def _do_settings(self, args, kid):
        return self.store.settings

    def _do_set(self, args, kid):
        settings = self.store.set(args)
        self.rotator.poke()
        return settings

    def _do_list(self, args, kid):
        start = max(0, int(args.get("from", 0)))
        photos = self.store.state["photos"]
        return {"photos": photos[start:start + LIST_PAGE], "total": len(photos),
                "more": start + LIST_PAGE < len(photos)}

    def _do_thumb(self, args, kid):
        if not self.store.has(args["id"]):
            raise Refused("not_found")
        return {}, photo.thumbnail(self.store.read(args["id"]))

    def _do_get(self, args, kid):
        ident, start = args["id"], args.get("at", 0)
        if not isinstance(ident, str) or not isinstance(start, int) or isinstance(start, bool) or start < 0:
            raise ValueError
        if not self.store.has(ident):
            raise Refused("not_found")
        size, piece = self.store.part(ident, start, GET_PIECE)
        if not piece:
            raise ValueError
        return {"size": size}, piece

    def _do_delete(self, args, kid):
        ids = args["ids"]
        if not isinstance(ids, list):
            raise ValueError
        deleted = self.store.delete([i for i in ids if isinstance(i, str)])
        self.rotator.poke()
        return {"deleted": deleted}

    def _do_show(self, args, kid):
        if not self.store.has(args["id"]):
            raise Refused("not_found")
        self.rotator.show(args["id"])
        return {"showing": args["id"]}

    def _do_next(self, args, kid):
        self.rotator.step(+1)
        return {"showing": self.store.state["showing"]}

    def _do_prev(self, args, kid):
        self.rotator.step(-1)
        return {"showing": self.store.state["showing"]}

    def _do_put_begin(self, args, kid):
        size, sha = args["size"], args["sha"]
        if not isinstance(size, int) or not isinstance(sha, str) or len(sha) != 64:
            raise ValueError
        if size < 16 or size > photo.FILE_MAX:
            raise Refused("bad_size")
        ident = sha[:16]
        if self.store.has(ident):
            self._upload = None
            return {"have": True, "id": ident}
        if size > self.store.free():
            raise Refused("full")
        self._upload = {"size": size, "sha": sha, "data": bytearray(), "broken": False}
        return {"have": False, "id": ident}

    def _do_put_end(self, args, kid):
        upload, self._upload = self._upload, None
        if upload is None:
            raise Refused("bad_request")
        data = bytes(upload["data"])
        if upload["broken"] or len(data) != upload["size"]:
            raise Refused("bad_size")
        if hashlib.sha256(data).hexdigest() != upload["sha"]:
            raise Refused("bad_hash")
        return self.keep(data)

    def keep(self, data):
        """Store an uploaded photo file (from Bluetooth or the hotspot) and let the rotation know."""
        try:
            ident, had = self.store.add(data)
        except photo.BadPhoto:
            raise Refused("bad_photo") from None
        except Full:
            raise Refused("full") from None
        self.rotator.poke()
        return {"id": ident, "photos": len(self.store.ids()), "have": had}

    def _do_hotspot_on(self, args, kid):
        if self.hotspot is None:
            raise Refused("failed")
        return self.hotspot.start()

    def _do_hotspot_off(self, args, kid):
        if self.hotspot is not None:
            self.hotspot.stop()
        return {}

    def _do_unpair(self, args, kid):
        self.store.remove_phone(kid)
        self.rotator.poke()
        return {}
