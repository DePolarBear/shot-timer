# Shot Timer - range log, target scoring and DIY shot timer

A free web app for pistol shooters. Log your range sessions, mark hits on the target (or let the app find them in a photo), see where your group goes, keep track of your guns and ammo, and time your drills with an optional DIY Bluetooth shot timer.

No account, no ads, no tracking. Everything stays on your phone and it works offline.

**Try it: [depolarbear.github.io/shot-timer](https://depolarbear.github.io/shot-timer/)**

![Range, photo hole detection, stats, guns and timer](docs/overview.png)

## Why I made it

I'm a new shooter. When I started going to the range I wanted to know how many rounds I put through each gun, how much ammo I have left at home and, most of all, whether I'm actually getting better. I didn't find one simple app that did all of it on Android, so I built my own.

## Features

### Range
- Start a session: pick a gun, the ammo and the distance.
- Mark hits by tapping the target. A magnifier shows the exact spot under your finger and you can fine-tune it before you let go.
- Pinch with two fingers (or use the + / - buttons) to zoom in on the target.
- Split the session into rounds, record a miss, undo the last shot.
- Scoring works like in a match: a hole that touches a ring line counts the higher ring, and inner tens (X) are counted. The hole size comes from the calibre (9x19 = 9 mm, .22 LR = 5.6 mm and so on).
- The session is saved as you go, so closing the app at the range loses nothing.
- When you finish, the rounds fired are added to the gun and deducted from your ammo stock.

### Holes from a photo
- Take a photo of the target or upload one from the gallery.
- The app finds the target, straightens the photo, finds the holes and shows them as yellow rings.
- Tap a ring to remove a wrong one, tap a hole without a ring to add it (pink), undo any edit.
- Holes you already recorded in this session are skipped, so you can shoot several rounds into the same target without patching it.

### Group analysis
- **Group centre** (mean point of impact): how far and in which direction your shots land on average, for example "2.1 cm, left 1.8, low 1.1".
- **Extreme spread** and **mean radius** in cm and in MOA, so a 15 m session can be compared with a 20 m one.
- A green cross and a dashed circle show the group on the target.

### Stats
- Average points per shot and group size over time, with a trend of your last 3 sessions.
- All shots from the selected sessions on one target, to see where you tend to miss.
- Comparison by gun and by ammo.
- Filters for period, gun and ammo, plus a plain table view.

### Guns and ammo
- Your guns and your ammo at home.
- Round count per gun: rounds fired before you started using the app, plus every saved session, plus manual entries (for example a match or a range day without the app).
- Backup of all data to a file and restore on another phone.

### Shot timer (optional DIY hardware)
- Works with a cheap M5StickC Plus2 over Bluetooth.
- Random start delay, beep, then it detects shots by sound and, when worn on the wrist, by recoil from the accelerometer.
- Modes: no limit, 1 shot, 3 shots. Shows first shot, splits and total time.
- Start a drill from the phone, so a friend can run the timer while you hold the gun.
- History with best and average times and CSV export.

### Also
- English and Slovak (switch in the top right corner).
- Light and dark mode.
- Installable as an app (PWA) and works without internet.

## Getting started

1. Open **[depolarbear.github.io/shot-timer](https://depolarbear.github.io/shot-timer/)** in Chrome on your phone.
2. Install it: tap **Install as app**, or use the browser menu and choose **Add to Home screen**.
3. In **Guns & ammo**, add your gun and the ammo you have at home.
4. In **Range**, start a session and tap your hits, or take a photo of the target.
5. Every now and then, save a backup in **Guns & ammo > Data backup**.

The app is developed and tested in Chrome on Android and desktop. Other modern browsers should work for everything except the Bluetooth timer, which needs Web Bluetooth (Chrome or Edge on Android, Windows, macOS and Linux; not available on iPhone).

## Taking a good target photo

- The whole target in the frame, as straight on as you can.
- Flat paper and good light, avoid strong glare.
- Black pasters over old holes are fine, the app ignores them.

Supported target for now: **ISSF 25 m precision / 50 m pistol target** (rings 1 to 10, 50 cm across, black aiming mark of rings 7 to 10).

## How hole detection works

It runs completely on the phone, in plain JavaScript on a canvas. There is no server and no machine learning model.

1. **Find the target:** the black aiming mark is the largest solid dark ellipse surrounded by white paper.
2. **Straighten:** the ellipse is turned into a circle, then the scale and centre are refined on the thin white rings 8, 9 and 10, perspective is fitted on all printed rings, and rotation is read from the ring numbers.
3. **Find holes:** the photo is remapped to 2 px per mm. Holes are dark cores compared with the local background, or bright torn paper inside the black. Ring lines and numbers are filtered out, and pasters are recognised by size.
4. **You review:** nothing is recorded until you confirm.

On test photos with known hole positions the average error was about 0.2 mm for moderate angles. It finds less when the print is very black and the backing behind the target is dark too, or when the paper is very wavy. That is what the "Search more sensitively" button and manual editing are for.

## DIY Bluetooth shot timer

**Hardware:** M5StickC Plus2 (ESP32 with microphone, accelerometer, buzzer, display and battery). The M5 Speaker 2 HAT is an optional add-on for a louder beep.

**Firmware:** [`firmware/shot_timer.ino`](firmware/shot_timer.ino)

1. In the Arduino IDE, add the M5Stack boards and select **M5StickCPlus2**.
2. Install the libraries **M5Unified** and **NimBLE-Arduino** (version 2.x).
3. Upload the sketch.

**On the device:** the big front button starts a drill, cancels the wait or stops timing. The side button changes the mode; after a drill it steps through the shots, and holding it goes back to the menu. The texts on the device screen are in Slovak.

**In the app:** open **Timer**, tap **Connect timer** and pick **ShotTimer**. The recoil switch turns accelerometer detection on (at the range, worn on the wrist) or off (sound only, good for testing at home).

<details>
<summary>Bluetooth protocol</summary>

Service `964b9c20-ceee-417e-8776-b3af195d450d`

| Characteristic | UUID | Direction |
|---|---|---|
| Commands | `71c3f70e-32e7-4279-83c9-78e0732dbca3` | phone to timer (write) |
| Events | `d1b6e690-9c1d-4b72-b91e-efbcf7163b70` | timer to phone (notify) |

Commands: `START`, `STOP`, `MODE 0|1|3`, `ACC 0|1`, `STATUS`

Events: `STATE IDLE|WAIT|RUN|DONE`, `MODE n`, `ACC 0|1`, `BAT percent`, `SHOT index time split`, `MAX mic g`, `ERR command`

</details>

## Privacy

There are no accounts, no analytics and no server. All data is kept in your browser's storage on your device. The backup is a plain JSON file that you keep yourself. Photos of targets are processed on the phone and are not stored, only the hole positions are.

## Project structure

```
index.html            the whole app: UI, logic, charts and image processing
sw.js                 service worker for offline use
manifest.webmanifest  install as an app
icon-*.png            app icons
firmware/             M5StickC Plus2 shot timer sketch
docs/                 screenshots
```

No build step, no dependencies. Open `index.html` through any local web server to develop.

## Safety

This is a training aid. Always follow your range's rules, the range officer's commands and the basic rules of firearm safety. Only handle your phone when it is safe to do so, never with a loaded gun in your hand.

## Feedback

Issues and pull requests are welcome. Photos of targets where the hole detection fails are especially useful.

## License

MIT, see [LICENSE](LICENSE).
