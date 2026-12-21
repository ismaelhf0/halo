# Halo

A virtual camera for Linux. Halo takes your webcam, blurs or replaces what's behind you, adds a status, and can put your screen in the picture. It publishes the result as a PipeWire camera named **Halo**, so any call app (Discord, Vesktop, browsers, OBS) can pick it.

## What it does

- **Background blur or replacement**: six background slots, for pictures or video loops (mp4, webm, mov, mkv, gif). Add your own by dropping a file on a slot. A starter set is generated on first run.
- **A clean cutout**: a fast person-segmentation model runs on every frame. Each mask is drawn on the frame it was found in. Edges are snapped to the picture with a guided filter and steadied only where nothing moved, so they neither flicker nor trail behind you.
- **Screen sharing in the camera**: show your screen with you in a round bubble, side by side, behind you as a floating panel between you and your background (for depth, like a presenter), or the screen alone. You pick the monitor or window once through the desktop portal. If the share stops, Halo falls back to the camera.
- **Status on the camera**: tags such as "be right back", "deep work" or your own words, a focus countdown, and an away card when you leave your desk.
- **Now playing**: what Spotify (the app or the web app) or another music app is playing, as a card with the cover, the song, the artist and a progress bar, beside your status; or as your status tag when you have none. It can also pause the music while a call watches the camera, and play it again after.
- **Camera tuning**: brightness, contrast, colour, warmth, shadows, sharpness and noise reduction, with presets (natural, warm, cool, studio, low light, vivid) and auto light.
- **Anti-flicker**: matches the camera's frame rate to 50 Hz or 60 Hz mains lighting.
- **Smooth animations** between layouts, statuses and the away card.

Halo runs as a user service (`halo engine`). The window and the `halo` command both control it, so the camera keeps working when the window is closed. The webcam is only opened while an app is watching.

## Build and install

Requirements: Qt 6 (base and declarative), OpenCV (4.9 or later, with `dnn` and `videoio`), PipeWire, CMake, and a C++20 compiler. Screen sharing also needs `xdg-desktop-portal` with a ScreenCast backend.

On Arch Linux:

```sh
sudo pacman -S --needed base-devel cmake qt6-base qt6-declarative opencv vtk hdf5 pipewire
bin/build
cmake --install build --prefix ~/.local
systemctl --user daemon-reload
systemctl --user enable --now halo
```

Then open **Halo** from your app launcher, or run `halo`. To check that everything Halo needs is in place, run `halo doctor`.

Run the tests with `bin/test`.

## Using it from the command line

```sh
halo status                 # what the camera is doing
halo set effect blur        # off | blur | picture | toggle
halo background 3           # use background slot 3
halo background add 4 ~/Videos/loop.mp4
halo screen stage           # bubble | side | stage | screen | pick | off
halo set stageSide left     # the panel's side in stage: left | right
halo say brb                # or: halo say "back at 3"
halo focus 25               # a 25-minute focus countdown
halo set preset studio
halo set flicker 50
halo set music card         # off | card | track | generic
halo set musicCard column   # row | column
halo set musicPause on
halo snapshot shot.png      # save what the call sees
```

`halo --help` lists every command and setting.

## Keys in the window

| Key | Action |
| --- | --- |
| `1` `2` `3` | No effect, blur, picture |
| `Space` | Effect on or off |
| `[` `]` | Less or more blur |
| `G` | Next background |
| `D` | Screen in a bubble, or back to camera only |
| `B` | Be right back |
| `P` | 25-minute focus countdown |
| `T` | Type your own status |
| `0` | Clear the status |
| `A` | Away card on or off |
| `F` | Mirror the status text |
| `M` | Mirror the video |
| `=` `-` | Bigger or smaller status text |
| `?` | Show all keys |
| `Q` | Quit the window (the camera keeps running) |

## Credits

Person segmentation uses Google's [MediaPipe selfie segmentation (landscape)](https://storage.googleapis.com/mediapipe-assets/selfie_segmentation_landscape.tflite) model, licensed under Apache-2.0. It isn't stored in this repository: the build downloads it and checks its SHA-256.

## License

[MIT](LICENSE)
