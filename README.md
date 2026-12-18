# inkyFrame

A photo frame on a Pimoroni Inky Impression 13.3 (1600 x 1200, six inks) that never joins a network. An app for iPhone
and iPad talks to it over Bluetooth. To send photos, the app asks the frame to switch on its own Wi-Fi network for as long
as that takes, sends over that, and the network goes off again.

| folder | what |
|---|---|
| `pi/` | the frame's software for a Raspberry Pi (Python) |
| `ios/` | the iPhone and iPad app (SwiftUI) |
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
curl -fsSL https://raw.githubusercontent.com/avandeputte/inkyFrame/main/pi/install.sh | sudo bash -s -- --forget-wifi
```

`--forget-wifi` removes every saved Wi-Fi network at the end and turns Wi-Fi off, so from then on the frame is on
no network (and your SSH session ends). Leave `-s -- --forget-wifi` off while you are still trying things; run it again
with it when you are done. To update later, give the Pi a network again (a keyboard and screen, or the SD card in
Raspberry Pi Imager) and run the same command again.

The frame shows "No photos yet" until the app sends some.

| button | does |
|---|---|
| A | next photo |
| A, held 2 seconds | lets one phone pair, for two minutes |
| A, held 10 seconds | resets the frame: every paired phone, every photo and the settings are gone, and the panel says how to pair |

Button A is the only button a frame uses; the Inky's other three do nothing (the previous photo and pause are in the
app). A frame on a battery (the ESP32 one) sleeps between photos with its radio off: there a press of A wakes it, and
a press while it is awake shows the next photo.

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

## The iPhone and iPad app

```sh
cd ios
brew install xcodegen && xcodegen
open inkyFrame.xcodeproj
```

Run it on an iPhone or an iPad (the simulator has no Bluetooth). Tap Add a frame, pick the frame, hold button A on the frame
for two seconds when the app asks. The first time, the app then asks for the frame's name, how it hangs, how often
the photo changes and its quiet hours. After that the app connects by itself.

Without a frame, Try a demo frame opens a frame that lives inside the app, with six sample pictures. Everything
works on it, also in the simulator, except the frame's own Wi-Fi: photos always take the short way.

- The plus button picks photos. Each is cropped to the frame's shape; tap one to move and zoom it, and to see it as
  the six inks will make it.
- A photo can be given a look: Pop dots or Red and blue are made in the app. Redraw as an illustration (comic,
  cartoon, poster, pop art, neon and more) asks Google Gemini, once you have pasted an API key of your own into the
  settings, or Apple's Image Playground. You can add looks of your own, each with a name and your description of
  the style. Only then does a photo leave the phone, and only to the one you tap.
- Tap a photo on the frame to see it large, the way the frame shows it in its six inks, and to show it on the
  frame now or delete it from the frame. The large picture is read back from the frame the first time, which takes
  a while over Bluetooth; a photo that is in the backup shows at once.
- Photos go over the frame's own Wi-Fi, one photo or many: iOS asks whether the app may join the network
  `inkyFrame-xxxx`, and the phone returns to its usual network afterwards. If the network cannot be used, the
  photos go over Bluetooth, which is much slower. A backup and a restore only go over the frame's Wi-Fi.
- Settings: name, how often the photo changes, shuffle, quiet hours, how the frame hangs.
- Backup, in the settings: Back up now copies the frame's photos and settings to the app's folder in iCloud Drive
  (iCloud Drive, inkyFrame, Backups; on a phone without iCloud Drive, On My iPhone, inkyFrame, Backups in the
  Files app); only photos that are new since the last time are fetched. Restore
  from a backup puts the photos a frame is missing back on it, on the same frame or another one. The photos are
  kept the way the frame stores them, in its six inks, not as the originals: in `photos` as the files a frame
  takes, and in `pictures` as JPEG pictures that any app can open. A picture shows the photo the way the frame
  does at arm's length: the dots of the inks run together, so no grid of dots shows at any size.

The frame has no clock of its own. It takes the time from the phone every time the app connects, and keeps it
across a restart as well as a Pi without a clock chip can.

The app's privacy policy is [docs/PRIVACY.md](docs/PRIVACY.md).

## How it is kept private

- Bluetooth requests are encrypted and signed with a key the phone and the frame agree on while pairing (X25519,
  then AES-256-GCM). Pairing needs a finger on the frame's button.
- Photo bytes sent to the frame over Bluetooth are not encrypted, only checked against a hash sent in an encrypted
  request. Photos read back over Bluetooth for a backup are encrypted.
- Photos stay on the phone and the frame, with two exceptions, both your own choice. A photo you choose to redraw as
  an illustration goes, cropped, to Google Gemini (under your own key and Google's terms for it; the app asks you to
  agree before the first one) or to Apple's Image Playground, whichever you tap. A backup of the frame, if you make one, is kept in your own iCloud Drive.
- The frame's Wi-Fi network is open, to keep joining simple, and is only up for the minutes a batch takes. It routes
  nowhere, and an upload or a download needs a one-time token that only travels over the encrypted Bluetooth
  channel. Photos sent or fetched over it are not encrypted on the air.

## License

Copyright © 2026 Alex Van de Putte.

inkyFrame is free software: you can redistribute it and/or modify it under the terms of the GNU General Public
License, version 3, as published by the Free Software Foundation. It is distributed in the hope that it will be
useful, but without any warranty. The full text is in [LICENSE](LICENSE).
