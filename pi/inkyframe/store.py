"""What the frame keeps: photo files, the order they show in, settings and the paired phones."""

import json
import os
import secrets
import shutil
import threading
import time

from . import photo

HANGS = ("landscape", "portrait")
DEFAULTS = {"name": "inkyFrame", "interval": 60, "order": "sequence", "quiet": None, "hang": "landscape",
            "paused": False}
RESERVE = 32 * 1024 * 1024  # never fill the card to the brim
PHONES_MAX = 8


class Full(Exception):
    pass


class Store:
    def __init__(self, root):
        self.root = root
        self.photos_dir = os.path.join(root, "photos")
        os.makedirs(self.photos_dir, exist_ok=True)
        self._path = os.path.join(root, "state.json")
        self._lock = threading.RLock()
        try:
            with open(self._path, encoding="utf-8") as handle:
                self.state = json.load(handle)
        except FileNotFoundError:
            self.state = {}
        self.state.setdefault("id", secrets.token_hex(6))
        self.state.setdefault("settings", {})
        if self.state["settings"].get("name") == DEFAULTS["name"]:
            del self.state["settings"]["name"]  # from before frames had names of their own
        self.state.setdefault("phones", [])
        self.state.setdefault("photos", [])  # [{id, t, s}] in show order
        self.state.setdefault("showing", None)
        self.state.setdefault("changed", 0)  # when the panel last changed
        self.state.setdefault("tz", 0)
        self.state.setdefault("queue", [])  # what is left of a shuffle round
        # a line without a file, a file without a line
        on_disk = {name[:-4] for name in os.listdir(self.photos_dir) if name.endswith(".ifp")}
        self.state["photos"] = [p for p in self.state["photos"] if p["id"] in on_disk]
        for stray in sorted(on_disk - {p["id"] for p in self.state["photos"]}):
            # put there by hand (python -m inkyframe add), or left by a power cut
            try:
                data = self.read(stray)
                if photo.photo_id(data) != stray:
                    raise photo.BadPhoto("name is not its id")
                photo.frame(data)
                self.state["photos"].append({"id": stray, "t": int(os.path.getmtime(self.path(stray))),
                                             "s": len(data)})
            except (photo.BadPhoto, OSError):
                os.remove(self.path(stray))
        for name in os.listdir(self.photos_dir):
            if name.endswith(".part"):
                os.remove(os.path.join(self.photos_dir, name))
        self.save()

    def save(self):
        with self._lock:
            temp = self._path + ".new"
            with open(temp, "w", encoding="utf-8") as handle:
                json.dump(self.state, handle)
                handle.flush()
                os.fsync(handle.fileno())
            os.replace(temp, self._path)

    # settings

    @property
    def tag(self):
        """The last four characters of the frame's id, in capitals: what tells this frame from the next one."""
        return self.state["id"][-4:].upper()

    @property
    def own_name(self):
        """What this frame is called until somebody gives it a name, and always over Bluetooth and on its pairing
        screen: inkyFrame and its tag, such as "inkyFrame 336E", so that frames side by side can be told apart."""
        return "inkyFrame " + self.tag

    @property
    def settings(self):
        return {**DEFAULTS, "name": self.own_name, **self.state["settings"]}

    def set(self, changes):
        """Take the settings in `changes` that are valid; raise ValueError on one that is not."""
        clean = {}
        for key, value in changes.items():
            if key == "name" and isinstance(value, str) and value.strip():
                clean[key] = value.strip()[:40]
            elif key == "interval" and isinstance(value, int) and not isinstance(value, bool) and 5 <= value <= 10080:
                clean[key] = value
            elif key == "order" and value in ("sequence", "shuffle"):
                clean[key] = value
            elif key == "hang" and value in HANGS:
                clean[key] = value
            elif key == "paused" and isinstance(value, bool):
                clean[key] = value
            elif key == "quiet" and (value is None or _is_quiet(value)):
                clean[key] = value and {"from": value["from"], "to": value["to"]}
            else:
                raise ValueError(key)
        with self._lock:
            self.state["settings"].update(clean)
            if "order" in clean:
                self.state["queue"] = []
            self.save()
        return self.settings

    # photos

    def path(self, ident):
        return os.path.join(self.photos_dir, ident + ".ifp")

    def ids(self):
        return [p["id"] for p in self.state["photos"]]

    def has(self, ident):
        return ident in self.ids()

    def free(self):
        return max(0, shutil.disk_usage(self.root).free - RESERVE)

    def read(self, ident):
        with open(self.path(ident), "rb") as handle:
            return handle.read()

    def part(self, ident, start, length):
        """(size of the photo file, up to `length` of its bytes from `start`)."""
        with open(self.path(ident), "rb") as handle:
            size = handle.seek(0, os.SEEK_END)
            handle.seek(start)
            return size, handle.read(length)

    def add(self, data):
        """Check and keep a photo file. Returns (id, already had it)."""
        ident = photo.photo_id(data)
        with self._lock:
            if self.has(ident):
                return ident, True
            if len(data) > photo.FILE_MAX:
                raise photo.BadPhoto("too large")
            photo.frame(data)
            if len(data) > self.free():
                raise Full()
            temp = self.path(ident) + ".part"
            with open(temp, "wb") as handle:
                handle.write(data)
                handle.flush()
                os.fsync(handle.fileno())
            os.replace(temp, self.path(ident))
            self.state["photos"].append({"id": ident, "t": int(time.time()), "s": len(data)})
            if self.settings["order"] == "shuffle":
                self.state["queue"].insert(secrets.randbelow(len(self.state["queue"]) + 1), ident)
            self.save()
        return ident, False

    def delete(self, idents):
        with self._lock:
            gone = [i for i in idents if self.has(i)]
            self.state["photos"] = [p for p in self.state["photos"] if p["id"] not in gone]
            self.state["queue"] = [i for i in self.state["queue"] if i not in gone]
            self.save()
            for ident in gone:
                try:
                    os.remove(self.path(ident))
                except FileNotFoundError:
                    pass
        return len(gone)

    # phones

    def phone(self, kid):
        for entry in self.state["phones"]:
            if entry["kid"] == kid:
                return entry
        return None

    def add_phone(self, kid, key_hex, name):
        with self._lock:
            self.state["phones"].append({"kid": kid, "key": key_hex, "name": str(name)[:40], "t": int(time.time())})
            self.state["phones"] = self.state["phones"][-PHONES_MAX:]
            self.save()

    def remove_phone(self, kid):
        with self._lock:
            self.state["phones"] = [p for p in self.state["phones"] if p["kid"] != kid]
            self.save()

    def reset(self):
        """Back to how the frame was new: no phones, no photos, the settings as they come. How the frame hangs is
        kept, because that is how it is fixed to the wall, and so is its id."""
        with self._lock:
            hang = self.settings["hang"]
            self.state["phones"] = []
            self.state["photos"] = []
            self.state["queue"] = []
            self.state["showing"] = None
            self.state["changed"] = 0
            self.state["settings"] = {} if hang == DEFAULTS["hang"] else {"hang": hang}
            self.save()
            for name in os.listdir(self.photos_dir):
                try:
                    os.remove(os.path.join(self.photos_dir, name))
                except OSError:
                    pass


def _is_quiet(value):
    return (isinstance(value, dict) and all(
        isinstance(value.get(k), int) and not isinstance(value.get(k), bool) and 0 <= value[k] < 1440
        for k in ("from", "to")) and value["from"] != value["to"])
