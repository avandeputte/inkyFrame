# inkyFrame protocol, version 1

This is the contract between a frame (Raspberry Pi or ESP32-S3 driving an Inky Impression 13.3) and the iPhone app.
Everything a frame has to do is small on purpose: it stores opaque files, inflates one stream to the panel, and
answers short JSON messages. All picture work (crop, turn, resize, dither, thumbnail) happens on the phone.

## Photo file (`.ifp`)

All integers little endian.

| offset | size | what |
|---|---|---|
| 0 | 4 | magic `IFP1` |
| 4 | 2 | width, 1600 |
| 6 | 2 | height, 1200 |
| 8 | 4 | `T`, length of the thumbnail |
| 12 | 4 | `F`, length of the frame stream |
| 16 | T | thumbnail, a JPEG no larger than 16384 bytes (the frame never decodes it) |
| 16+T | F | the panel frame, raw DEFLATE (no zlib header) |

The inflated frame is exactly 960,000 bytes: what the EL133UF1 glass takes, in the order it takes it.

- 4 bits per pixel, first pixel in the high nibble.
- Ink codes: 0 black, 1 white, 2 yellow, 3 red, 5 blue, 6 green. No other value is allowed.
- The picture as it looks on the panel lying landscape (1600 wide, 1200 high, the way up the Pimoroni library draws it) is turned a
  quarter clockwise, giving 1600 rows of 1200 pixels. Bytes 0 to 479,999 are the left 600 pixels of every row, row by
  row (first controller); bytes 480,000 to 959,999 are the right 600 pixels (second controller).

With `P[y][x]` the ink at column x, row y of the landscape picture, pixel `c` of row `r` of the turned picture is
`P[1199 - c][r]`.

A frame that hangs upright or upside down stores the same thing: the app turns the picture before packing it.

A photo's id is the first 8 bytes of the SHA-256 of the whole file, as 16 lowercase hex digits.

## Bluetooth LE

Service `8f2c29d1-af8b-4b48-baca-0ac479dfc34a`, advertised with the frame's own name as the local name: `inkyFrame` and
the last four characters of the frame id in capitals, such as `inkyFrame 336E`, so that frames side by side can be
told apart. It stays that whatever name the frame is given in the app.

| characteristic | uuid | properties | use |
|---|---|---|---|
| RX | `8f2c0001-af8b-4b48-baca-0ac479dfc34a` | write | requests, phone to frame |
| TX | `8f2c0002-af8b-4b48-baca-0ac479dfc34a` | notify | replies, frame to phone |
| DATA | `8f2c0003-af8b-4b48-baca-0ac479dfc34a` | write without response | photo bytes |

No Bluetooth pairing or bonding is used; trust is the key from the pairing step below.

### Fragments

A message is cut into fragments that fit one write or one notification. Each fragment starts with one flag byte:
`0x01` first fragment, `0x02` last fragment, `0x04` the message is encrypted (same on every fragment of it).
A message is at most 16,384 bytes once joined. The frame sizes its notifications from the `mtu` in `hello`.

### Message

A message body is UTF-8 JSON, optionally followed by one `0x00` byte and binary data (only `thumb` and `get`
replies use that).

Request: `{"i": 7, "c": "status", "a": {...}, "s": "<session>", "n": 3}`
Reply: `{"i": 7, "ok": true, "r": {...}}` or `{"i": 7, "ok": false, "e": "not_found"}`

An encrypted message is `kid (4 bytes) | nonce (12 bytes) | AES-256-GCM ciphertext and tag`, with one byte of
additional data: `Q` on requests, `R` on replies. `s` is the session string from the last `hello`; `n` must be
larger than the last `n` the frame accepted in that session. That is what stops a recorded request being replayed,
and it costs the frame no writes to storage.

Error codes: `bad_request`, `unpaired` (unknown key, sent in the clear), `stale` (old session or `n`: say `hello`
again), `pairing_closed`, `not_found`, `full`, `busy`, `bad_size`, `bad_hash`, `bad_photo`, `failed`.

### In the clear

| command | arguments | reply |
|---|---|---|
| `hello` | `mtu`: largest notification the phone takes | `proto` 1, `id` frame id, `name`, `hw` (`pi`, `esp32`), `version`, `pairing` (window open), `s` new session |
| `pair` | `pub`: X25519 public key, base64; `name`: the phone's name | `pub`: the frame's, base64; `kid`: 8 hex digits |

`pair` only works while the pairing window is open (hold button A for two seconds; it stays open two minutes and
closes after one phone pairs). Both sides derive the key with HKDF-SHA256: input the X25519 shared secret, salt the
frame id as UTF-8, info `inkyFrame pair 1`, 32 bytes. A frame keeps up to 8 phones and drops the oldest.

### Encrypted

| command | arguments | reply |
|---|---|---|
| `status` | | `name`, `photos`, `free` (bytes), `showing` (id or null), `paused`, `next` (epoch seconds of the next change, or null), `clock` (true once a phone set it), `hotspot` (`off`, `starting`, `on` or `failed`), `battery` (percent or null), `max` (largest photo file accepted) |
| `time` | `t` epoch seconds, `tz` minutes east of UTC | `{}` |
| `settings` | | the settings object |
| `set` | any of the settings | the settings object |
| `list` | `from` (index, default 0) | `photos`: up to 50 of `{id, t (added), s (bytes)}` in show order, `total`, `more` |
| `thumb` | `id` | `{}` and the JPEG as binary |
| `get` | `id`, `at` (offset into the photo file, default 0) | `size` of the whole file, and as binary the next piece from `at`, at most 12,000 bytes. `bad_request` when `at` is not inside the file |
| `delete` | `ids` | `deleted` |
| `show` | `id` | `showing` |
| `next`, `prev` | | `showing` |
| `put_begin` | `size`, `sha` (SHA-256 of the file, hex) | `have` (already stored, send nothing), `id` |
| `put_end` | | `id`, `photos` |
| `hotspot_on` | | `ssid`, `psk`, `url`, `token`, `idle` (seconds without an upload or a download before it turns itself off). The network is up once `status` says `on` |
| `hotspot_off` | | `{}` |
| `unpair` | | `{}`, and this phone's key is forgotten |

Settings: `name` (text; the frame's own name, as advertised, until it is given another), `interval` (minutes between photos, 5 to 10080), `order` (`sequence` or `shuffle`),
`quiet` (`null`, or `{"from": 1320, "to": 420}` in minutes after midnight: no changes in between), `hang`
(how the frame hangs, which only the app acts on: `landscape`, or `portrait` with the panel's own top edge on the
right), `paused`. A frame that runs on a battery also has `battery_text` (true or false: the battery level in
very small print in the bottom right corner of every picture, as it was when the picture was drawn). A frame
without that setting leaves it out of the settings object and refuses it in `set`, so an app sends it only to a
frame that listed it.

### Sending a photo over Bluetooth

1. `put_begin`. If `have` is true the frame already has it.
2. Write the file to DATA in order. Each write is `offset (4 bytes) | bytes`. A write whose offset is not the number
   of bytes received so far makes the upload fail at `put_end`.
3. `put_end`. The frame checks size and hash, checks the photo, stores it and answers.

One upload at a time; a new `put_begin` drops an unfinished one.

### Reading a photo back (for a backup)

Ask `get` with `at` 0, then again with `at` the number of bytes received so far, until `size` bytes are there. The
file's id (the start of its SHA-256) is the check that it arrived whole. A frame that does not know `get` answers
`bad_request`.

## Hotspot, for photos

`hotspot_on` makes the frame start its own Wi-Fi network with a small HTTP server; nothing is routed anywhere. The
network is open (`psk` is empty; a frame may name a WPA2 password there instead) with a fresh name suffix every
time, and an upload or a download needs the fresh `token`, which only travels over the encrypted Bluetooth channel.
The app joins it, sends or fetches, and says `hotspot_off` over Bluetooth. The frame turns it off by itself after
`idle` seconds without an upload or a download.

| request | reply |
|---|---|
| `GET {url}/ping` | `200` |
| `PUT {url}/photo`, header `X-Frame-Token`, body the `.ifp` file | `200` `{"id": "...", "have": false}`; `403` wrong token; `400` `{"e": "bad_photo"}`; `507` `{"e": "full"}` |
| `GET {url}/photo/{id}`, header `X-Frame-Token` | `200` and the `.ifp` file; `403` wrong token; `404` `{"e": "not_found"}` |

## Buttons

Only button A is used: a press shows the next photo. Held two seconds and let go it opens pairing; held ten seconds it
resets the frame: every phone, every photo and the settings are gone (how it hangs and its id are kept). The Inky's
other three buttons are not read. On a frame
that sleeps with its radio off (the ESP32 one), a press of A wakes it and does nothing more; pressed while the frame
is awake it shows the next photo. A hold that starts on a sleeping frame counts from the press that woke it. A frame without photos says on its panel
what to do next: how to pair while no phone is paired, otherwise to add photos.
