# NUNO Player

A modern reimagining of the iPod mini, built with premium components and focused on exceptional audio quality. NUNO combines the iconic Click Wheel interface with audiophile-grade hardware to create a dedicated music player that brings joy back to music listening.

## Project Status: Early Development 🚧

There is a board design and firmware for it, but no hardware has been built yet. The desktop simulator plays music today.

- **Board**: [`hardware/`](hardware/README.md), a 43.6 x 87.5 mm board that fits a second-generation iPod mini shell on paper. Designed and rule-checked, not fabricated.
- **Firmware**: builds for that board. Its drivers are tested on a computer against models of the chips, never on real ones.
- **Simulator**: the same menus, audio pipeline and decoders on your desktop.

### Hardware

| Part | Chip | Driver |
|---|---|---|
| Processor | STM32U5A5ZJ (Cortex-M33, 160 MHz) | `src/platform/` |
| DAC and headphone amp | CS43131 | `src/drivers/cs43131/` |
| Display | ER-TFT1.69-3, 280 x 240 colour (ST7789) | `src/drivers/st7789/` |
| Click wheel | IQS7222A, plus five buttons and a hold switch | `src/drivers/iqs7222a/`, `src/core/input/` |
| Charger | BQ25622 | `src/drivers/bq25622/` |
| Fuel gauge | MAX17048 | `src/drivers/max17048/` |
| Storage | microSD, FAT32 or exFAT | `src/platform/sd_card.c` |
| USB drive | built into the processor, up to 480 Mbit/s | `src/platform/usb_drive.c`, TinyUSB |

This replaces the earlier Nucleo-H743 + WM8960 + IQS550 trackpad prototype. Its drivers (`src/drivers/wm8960`, `src/drivers/es9038q2m`, `src/platform/input/trackpad.c`) and tests (`tests/drivers`, `tests/platform`) are still in the tree but no longer built.

## Firmware

You need CMake, Ninja and the Arm GNU toolchain (`arm-none-eabi-gcc`), on your `PATH` or passed as `-DARM_GCC_DIR=/path/to/bin`.

```bash
git submodule update --init --depth 1 external/stm32u5xx_hal_driver external/cmsis_device_u5 external/cmsis_core external/FreeRTOS external/fatfs external/tinyusb
cmake -S . -B build-fw -G Ninja -DBUILD_SIM=OFF
cmake --build build-fw
```

This writes `nuno-firmware.elf`, `.hex` and `.bin` to `build-fw/`. Flash the board through J6 with an SWD probe and a Tag-Connect TC2030-NL cable, or over USB with the chip's built-in bootloader (join TP1 to +3V3 while powering up).

**Music:** put MP3 and FLAC files anywhere on a FAT32 or exFAT microSD card, in folders up to eight deep. Artist, album, title and track number come from the files' tags. The player opens every file the first time it sees a card, then remembers the result until the files change. It has room for roughly 10,000 songs.

**USB:** connect the player to a computer while it is switched on and the card appears as a drive. Playback stops until you eject it or pull the cable. **Always eject first**, or the last files you copied may be damaged. On a charger it plays as normal.

**Controls:** the wheel scrolls, or sets the volume in Now Playing. Hold Play for 2.5 seconds to switch off, and for one second to switch on. The screen goes dark after 15 seconds; any button or the wheel wakes it. Pulling out the headphones pauses. With the screen dark and nothing playing the processor stops its clocks to save power. After 10 idle minutes on battery the player switches itself off.

## Tests

The drivers, controls, music list, playback, USB drive, audio output ring and drawing code are tested on your computer. This also builds the simulator, so it needs SDL2 (see below).

```bash
git submodule update --init --depth 1 external/unity external/tinyusb
cmake -S . -B build && cmake --build build && ctest --test-dir build
```

## Simulator Quick Start

You can exercise the UI and menu flow locally without the embedded toolchain by building the SDL2 simulator target:

1. Ensure dependencies are installed (macOS examples shown):
   - `brew install cmake`
   - `brew install sdl2`
2. Configure and build the simulator:
   ```bash
   cmake -S . -B build -DBUILD_TESTS=OFF
   cmake --build build --target nuno-sim
   ```
3. Launch the simulator:
   ```bash
   ./build/nuno-sim                 # default device (iPod mini)
   ./build/nuno-sim --device nuno-mini   # the real board's screen and layout
   ./build/nuno-sim --music ~/Music  # your own MP3 and FLAC files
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
  blue selection **gradient** and a subtly shaded title bar.
- **Per-generation menus** – `Music`, `Settings` and `Now Playing` are
  universal; `Photos` appears on the colour models and `Videos` on the
  video-capable generations (5G, classic, nano 3G/4G/5G), matching the real
  lineup. Feature flags live in `DeviceProfile.features`.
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
- `Enter` – select menu item
- `Backspace` or `Esc` – go back
- `Space` – toggle play/pause state indicator
- In **Now Playing**, the wheel/scroll adjusts volume (like a real iPod); the
  audio engine applies the gain in software. Track changes are gapless.

### Simulator Trackpad Mode (experimental)
- Press `t` to toggle square trackpad mode on/off
- Drag inside the square (wheel bounding box) – scroll
- Tap zones: top=MENU, left=PREV, right=NEXT, bottom=PLAY
- Right click – CENTER/Select

## Sample Music Library

The repository bundles a small public-domain library so you can exercise the audio stack without any setup. The tracks live under `assets/music/bach/open-goldberg-variations/` and come from Kimiko Ishizaka’s CC0 recording of J.S. Bach’s *Goldberg Variations*. In the simulator, navigate to `Music → Songs` to browse them and press the centre button to play one. MP3 and FLAC files you add anywhere beneath `assets/music/` appear the next time it starts.

## Features (Planned)

### Audio
- CS43131 DAC with built-in headphone amplifier
- MP3 and FLAC, played without gaps (done); AAC, ALAC and WAV

### Interface
- Classic Click Wheel navigation
- 1.69" colour display
- Smooth scrolling and responsive UI

### Storage
- microSD cards up to 2 TB
- Browsing by artist, album and song (done)
- Loading music over USB (done, untested on hardware)

### Power Management
- Intelligent battery management
- USB-C charging

## Dependencies

### Audio Codecs
- **libFLAC** - Free Lossless Audio Codec for FLAC file support
  - Version: 1.4.3
  - License: BSD-like
  - Source: https://github.com/xiph/flac
