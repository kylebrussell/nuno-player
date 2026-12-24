# NUNO Player

A modern reimagining of the iPod mini, built with premium components and focused on exceptional audio quality. NUNO combines the iconic Click Wheel interface with audiophile-grade hardware to create a dedicated music player that brings joy back to music listening.

## Project Status: Early Development 🚧

There is a board design and firmware for it, but no hardware has been built yet. The desktop simulator plays music today.

- **Board**: [`hardware/`](hardware/README.md), a 43.6 x 87.5 mm board that fits a second-generation iPod mini shell on paper. Designed and rule-checked, not fabricated.
- **Firmware**: builds for that board. Its drivers are tested on a computer against models of the chips, never on real ones.
- **Simulator**: the same menus, audio pipeline and decoders on your desktop.
- **Disc Ripper**: [`dock/`](dock/README.md), a dock with a CD drive that copies your CDs to the player. Board, firmware, software and printed case, also designed but not built.

![Main menu, music, Cover Flow, an album, Now Playing, the full cover, and the classic and dark colours](images/screens.png)

*Screens from the simulator, with made-up albums.*

### Hardware

| Part | Chip | Driver |
|---|---|---|
| Processor | STM32U5A5ZJ (Cortex-M33, 160 MHz) | `src/platform/` |
| DAC and headphone amp | CS43131 | `src/drivers/cs43131/` |
| Display | ER-TFT1.69-3, 280 x 240 colour (ST7789) | `src/drivers/st7789/` |
| Click Wheel | an original one, from a second-generation iPod mini | `src/drivers/apple_wheel/`, `src/core/input/` |
| Charger | BQ25622 | `src/drivers/bq25622/` |
| Fuel gauge | MAX17048 | `src/drivers/max17048/` |
| Storage | microSD, FAT32 or exFAT | `src/platform/sd_card.c` |
| USB drive | built into the processor, up to 480 Mbit/s | `src/platform/usb_drive.c`, TinyUSB |

This replaces the earlier Nucleo-H743 + WM8960 + IQS550 trackpad prototype. Its drivers (`src/drivers/wm8960`, `src/drivers/es9038q2m`, `src/platform/input/trackpad.c`) and tests (`tests/drivers`, `tests/platform`) are still in the tree but no longer built.

## Firmware

You need CMake, Ninja and the Arm GNU toolchain (`arm-none-eabi-gcc`), on your `PATH` or passed as `-DARM_GCC_DIR=/path/to/bin`.

```bash
git submodule update --init --depth 1 external/stm32u5xx_hal_driver external/cmsis_device_u5 external/cmsis_core external/FreeRTOS external/fatfs external/tinyusb external/alac external/fdk-aac
cmake -S . -B build-fw -G Ninja -DBUILD_SIM=OFF
cmake --build build-fw
```

This writes `nuno-firmware.elf`, `.hex` and `.bin` to `build-fw/`. Flash the board through J6 with an SWD probe and a Tag-Connect TC2030-NL cable, or over USB with the chip's built-in bootloader (join TP1 to +3V3 while powering up).

**Music:** put your files anywhere on a FAT32 or exFAT microSD card, in folders up to eight deep. The player opens every file the first time it sees a card, then remembers the result until the files change. It has room for roughly 9,000 songs.

| Format | Files | Up to |
|---|---|---|
| MP3 | `.mp3` | 320 kbit/s, constant or variable |
| AAC and HE-AAC | `.m4a`, `.m4b` | mono or stereo; not copy-protected ones |
| Apple Lossless | `.m4a` | 24-bit, 192 kHz |
| FLAC | `.flac` | 24-bit, 192 kHz |
| WAV and AIFF | `.wav`, `.aif`, `.aiff`, `.aifc` | 24-bit, 192 kHz |

High-resolution files reach the DAC at their own rate. 32-bit and floating-point files play too, with 24 bits of precision. Songs that share a rate follow each other without a gap.

**Covers** come from the picture inside the file, or else from `cover`, `folder`, `front` or `album.jpg` (or `cover.png`, `folder.png`) next to it. JPEG and PNG work, except interlaced PNG.

**Playlists** are `.m3u` or `.m3u8` files with paths relative to the playlist, up to 50 of them. You can also build one on the player: hold the center button on a song, album or artist to add it to *On-The-Go*.

**USB:** connect the player to a computer while it is switched on and the card appears as a drive. Playback stops until you eject it or pull the cable. **Always eject first**, or the last files you copied may be damaged. On a charger it plays as normal.

**CDs:** on the [Disc Ripper dock](dock/README.md), the player shows how far the copy is and then its result. Any touch clears that and brings back the menus, with the new album in them.

**Controls:**

| | In menus | In Now Playing |
|---|---|---|
| Wheel | scroll, faster the longer you turn | volume |
| Center | open or play | scrub, then full cover, then back |
| Hold center | add to On-The-Go | |
| Menu | back | back |
| Hold Menu | main menu | main menu |
| Next, Previous | change song | change song; Previous restarts it first |
| Hold Next, Previous | move through the song | move through the song |
| Play | play or pause; plays the chosen row if nothing is loaded | play or pause |
| Hold Play | switch off (2.5 s) | the same |

Any button switches the player on, and so does plugging it in or sliding Hold off. While Hold is on, the wheel and buttons do nothing. If you held a button when locking the player, release it after unlocking before pressing it again. If the battery has run down, plug in USB to restart.

**Settings:** shuffle (songs or albums), repeat, volume limit, backlight timer, brightness, equaliser, Sound Check (plays songs equally loud, if their tags say how), and three colour schemes. They survive a power-off, and so do the song, its position and the On-The-Go list.

**Power:** the screen goes dark after 15 seconds unless you change that; any button or the wheel wakes it. Pulling out the headphones pauses. With the screen dark and nothing playing the processor stops its clocks to save power. After 10 idle minutes on battery the player switches itself off. If it ever freezes, it restarts by itself within about two minutes.

## Tests

The drivers, controls, menus, music list, decoders, covers, playback, stored settings, USB drive and audio output ring are tested on your computer. This also builds the simulator, so it needs SDL2 (see below).

```bash
git submodule update --init --depth 1 external/unity external/tinyusb external/alac external/fdk-aac
cmake -S . -B build && cmake --build build && ctest --test-dir build
```

The dock has [its own tests](dock/README.md#building).

## Simulator Quick Start

You can exercise the UI and menu flow locally without the embedded toolchain by building the SDL2 simulator target:

1. Ensure dependencies are installed (macOS examples shown):
   - `brew install cmake`
   - `brew install sdl2`
   - `git submodule update --init --depth 1 external/alac external/fdk-aac`
2. Configure and build the simulator:
   ```bash
   cmake -S . -B build -DBUILD_TESTS=OFF
   cmake --build build --target nuno-sim
   ```
3. Launch the simulator:
   ```bash
   ./build/nuno-sim                 # default device (iPod mini)
   ./build/nuno-sim --device nuno-mini   # the real board's screen and layout
   ./build/nuno-sim --music ~/Music  # your own files
   ./build/nuno-sim --device ipod-5g
   ./build/nuno-sim --list          # list available device skins
   ```

### Device Skins (multiple iPod generations)

The simulator renders the same playback/UI engine through a runtime
**device profile** describing each generation's screen (size + colour model),
click wheel (scroll / touch / touch+buttons / click), chassis and theme.
Profiles live in `src/platform/sim/device_profiles.c`; adding a generation is a
one-line append.

- `--device <id>` – start on a specific generation (`--list` to see ids)
- `[` and `]` – cycle to the previous / next generation **live**, without
  restarting; playback and menu position carry over
- `--shot <file.bmp>` – render one frame of the current device and exit
  (headless preview capture)
- `--dock <file>` – show what the disc dock tells the player; see
  [how to try it](dock/README.md#building)
- `--keys <script>` – press buttons and turn the wheel from a script, with
  `--shot` saving a picture wherever it says `s`; `--help` lists the keys

Every body is laid out from the device's **real millimetre dimensions** through
one global pixels-per-mm constant, so the generations come out at their true
relative sizes: a nano is genuinely narrower and smaller than a classic, the
nano 3G is short & wide, and the nano 4G/5G are tall & narrow with **portrait**
screens. The screen footprint is the panel's real physical size, so it also
serves as the UI's logical resolution and occupies its authentic fraction of
the face (the early iPods wore big bezels; the 5G/classic and nano panels fill
much more of the body).

Current lineup:

- This project's own board: `nuno-mini`
- Full-size: `ipod-1g`, `ipod-2g`, `ipod-3g`, `ipod-4g`, `ipod-photo`,
  `ipod-5g`, `ipod-classic`
- iPod mini: `ipod-mini`, plus the anodized colour variants `ipod-mini-blue`,
  `ipod-mini-pink`, `ipod-mini-green`
- iPod nano: `ipod-nano` (1G), `ipod-nano2g`, `ipod-nano3g` (short & wide),
  `ipod-nano4g`, `ipod-nano5g` (portrait screens)

Each profile carries its own palette and main-menu feature set, so the same
engine renders each generation authentically:

- **Themes** – monochrome panels (1G–4G, mini) keep the original inverted
  selection bar; colour panels (photo, 5G, classic, every nano) get a glossy
  blue selection **gradient**, a subtly shaded title bar, covers and Cover Flow.
  Settings → Colors switches between these looks and a dark one.
- **Per-generation menus** – `Music`, `Settings`, `Shuffle Songs` and
  `Now Playing` are universal; `Extras` appears on every iPod, `Photos` on the
  colour models and `Videos` on the video-capable generations (5G, classic,
  nano 3G/4G/5G), matching the real lineup. Those three are only for looks.
  Feature flags live in `DeviceProfile.features`.
- **Faceplate hook** – a profile may set `chassis.faceplateImage` to a bitmap
  path; the sim then blits that image (loaded once and cached) scaled to the
  canvas instead of the procedural body. All shipped profiles leave it unset and
  use the procedural chassis.

### Simulator Controls
- Arrow keys or `j`/`k` – scroll through menu items
- Mouse wheel – scroll through menu items
- Click and drag around the click wheel ring – rotate the wheel (clockwise to move down)
- Click the wheel segments (`MENU`, `<<`, `>>`, `PLAY/PAUSE`) – trigger the corresponding buttons
- Click the center button – select menu item
- `Enter` – center button
- `Backspace`, `Esc` or the left arrow – `MENU`
- `Space` – `PLAY/PAUSE`
- `n` or the right arrow, and `p` – next and previous
- Hold a key or the mouse button to hold the button; see the table above
- Settings and the current song are remembered between runs

### Simulator Trackpad Mode (experimental)
- Press `t` to toggle square trackpad mode on/off
- Drag inside the square (wheel bounding box) – scroll
- Tap zones: top=MENU, left=PREV, right=NEXT, bottom=PLAY
- Right click – CENTER/Select

## Sample Music Library

The repository bundles a small public-domain library so you can exercise the audio stack without any setup. The tracks live under `assets/music/bach/open-goldberg-variations/` and come from Kimiko Ishizaka’s CC0 recording of J.S. Bach’s *Goldberg Variations*. In the simulator, navigate to `Music → Songs` to browse them and press the centre button to play one. Files you add anywhere beneath `assets/music/` appear the next time it starts.

## The typeface

The iPod mini used Apple's *Espy Sans*, which has no free version. The bitmap font here is drawn for this project: the letters visible in [a photo of a real mini's main menu](https://commons.wikimedia.org/wiki/File:Ipodminicroppedpng.png) follow it pixel for pixel, and the rest, including accented letters, are drawn to match.

## Still to do

- Build a board, and try any of this on it. By calculation, Apple Lossless at 24-bit, 192 kHz with the equaliser on leaves the processor the least to spare, about 15%, so try that first
- Podcasts and audiobooks that remember where you stopped in each
- Languages beyond those written in Latin letters: other characters show as `?`

## Libraries

These are in `external/`: libFLAC and minimp3 as copies, the rest as git submodules.

| Library | For | Licence |
|---|---|---|
| [libFLAC](https://github.com/xiph/flac) 1.4.3 | FLAC | BSD |
| [minimp3](https://github.com/lieff/minimp3) | MP3 | CC0 |
| [ALAC](https://github.com/macosforge/alac) | Apple Lossless | Apache 2.0 |
| [FDK AAC](https://github.com/mstorsjo/fdk-aac) | AAC | [Fraunhofer's own](https://github.com/mstorsjo/fdk-aac/blob/master/NOTICE): free to use and share with its source. **It grants no patent licence**, so get advice before you sell players. |
| [FreeRTOS](https://github.com/FreeRTOS/FreeRTOS-Kernel) | tasks | MIT |
| [FatFs](https://github.com/STMicroelectronics/stm32-mw-fatfs) | the card | BSD-style |
| [TinyUSB](https://github.com/hathach/tinyusb) | USB drive | MIT |
| ST's [HAL](https://github.com/STMicroelectronics/stm32u5xx-hal-driver) and CMSIS | the processor | BSD, Apache 2.0 |
