# inkyFrame

A photo frame on a Pimoroni Inky Impression 13.3 (1600 x 1200, six inks) that never joins a network. An iPhone app
sends it photos and settings over Bluetooth. For a large batch the app asks the frame to switch on its own Wi-Fi
network for a few minutes, sends over that, and the network goes off again.

| folder | what |
|---|---|
| `pi/` | the frame's software for a Raspberry Pi (Python) |
| `ios/` | the iPhone app (SwiftUI) |
| `docs/PROTOCOL.md` | the photo file and the Bluetooth and hotspot protocol both sides follow |

The app does all the picture work: it crops each photo to the frame's shape, dithers it to the six inks, turns it
for how the frame hangs and packs it the way the panel takes it. A photo ends up as a file of 100 to 400 KB. The
frame stores those files, shows the next one when the interval has passed, and answers the app. That split is what
lets the same app feed an ESP32-S3 frame later.

## The frame (Raspberry Pi)

You need a Pi with Bluetooth and Wi-Fi (Zero 2 W, 3, 4 or 5), Raspberry Pi OS Bookworm or later, and the Inky
Impression 13.3 on its header. Set the Wi-Fi country in Raspberry Pi Imager: the frame's own network needs it.

The install needs the internet once. With the Pi on Wi-Fi and you signed in over SSH:

```sh
# on the Mac, from the folder that holds this repository (it is private, so copy it rather than clone it on the Pi)
scp -r inkyFrame/pi pi@raspberrypi.local:inkyframe-pi
# on the Pi
sudo ./inkyframe-pi/install.sh --forget-wifi
```

`--forget-wifi` removes every saved Wi-Fi network at the end and turns Wi-Fi off, so from then on the frame is on
no network (and your SSH session ends). Leave it out while you are still trying things; run the installer again
with it when you are done. To update later, give the Pi a network again (a keyboard and screen, or the SD card in
Raspberry Pi Imager), copy `pi/` over again, and run the installer again.

The frame shows "No photos yet" until the app sends some.

| button | does |
|---|---|
| A | next photo |
| B | previous photo |
| C | pause or resume |
| D, held 2 seconds | lets one phone pair, for two minutes |
| D, held 10 seconds | forgets every paired phone |

Without the app, on the Pi itself:

```sh
sudo inkyframe add holiday.jpg more/*.jpg      # crop, dither and store
sudo systemctl restart inkyframe               # the frame takes them in when it starts
journalctl -u inkyframe -f                     # what it is doing
```

Photos and settings are in `/var/lib/inkyframe`.

### On a desk, without a panel

```sh
cd pi
python3 -m venv venv && venv/bin/pip install -r requirements.txt pytest
venv/bin/python -m pytest tests
venv/bin/python -m inkyframe --data /tmp/frame add some.jpg
venv/bin/python -m inkyframe --data /tmp/frame --simulate /tmp/frame/panel.png --no-bluetooth
```

## The iPhone app

```sh
cd ios
brew install xcodegen && xcodegen
open inkyFrame.xcodeproj
```

Run it on an iPhone (the simulator has no Bluetooth). Tap Add a frame, pick the frame, hold button D on the frame
for two seconds when the app asks. After that the app connects by itself.

- The plus button picks photos. Each is cropped to the frame's shape; tap one to move and zoom it, and to see it as
  the six inks will make it.
- Up to five photos go over Bluetooth, a few seconds each. Six or more go over the frame's own Wi-Fi: iOS asks once
  whether the app may join the network `inkyFrame-xxxx`, and the phone returns to its usual network afterwards.
- Settings: name, how often the photo changes, shuffle, quiet hours, how the frame hangs.

The frame has no clock of its own. It takes the time from the phone every time the app connects, and keeps it
across a restart as well as a Pi without a clock chip can.

## How it is kept private

- Bluetooth requests are encrypted and signed with a key the phone and the frame agree on while pairing (X25519,
  then AES-256-GCM). Pairing needs a finger on the frame's button.
- Photo bytes over Bluetooth are not encrypted, only checked against a hash sent in an encrypted request.
- The frame's Wi-Fi network has a fresh name, WPA2 password and upload token every time, shared over the encrypted
  Bluetooth channel, and it routes nowhere.
