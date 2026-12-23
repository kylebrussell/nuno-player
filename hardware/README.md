# nuno-mini hardware, rev D

A single 43.6 x 87.5 mm, 6-layer, 1.0 mm board that replaces the Nucleo + codec + trackpad stack and is sized for an iPod mini shell. KiCad 10 project in [`nuno-mini/`](nuno-mini), manufacturing files in [`fab/`](fab), schematic as [PDF](fab/nuno-mini-schematic.pdf).

**Status: designed, not built.** It passes KiCad's electrical and design rule checks, and the firmware's pin map matches its netlist. Nobody has fabricated, assembled or powered one. Read [Before you order](#before-you-order) first.

| Front: the display and Click Wheel lie on it | Back: all parts |
|---|---|
| ![Front of the board](images/top.png) | ![Back of the board](images/bottom.png) |

(The headphone jack, charger and display have no 3D model, so the renders show only their pads.)

- **Rev D** takes an original second-generation Click Wheel. [Check its fit, pin order and current draw](#connecting-the-click-wheel) before ordering.
- **Rev C** fits the shell, going by the measurements below. Rev B did not: it was 44 mm wide, but the shell's side rails leave 42.8 mm at the front, and the screen and wheel were not in line with the shell's openings.
- **Rev B** replaced rev A's Sharp display, which no distributor had in stock.

## Fit in an iPod mini shell

![Board, display, Click Wheel and battery inside the shell](images/fit.svg)

[`gen/check_fit.py`](gen/check_fit.py) checks the finished board against the shell in [`gen/shell.py`](gen/shell.py) every time the fab files are exported. The tightest places:

| Gap | mm |
|---|---|
| Board to each side wall | 0.30 |
| Board to the bottom end piece | 0, the board ends where a 1.5 mm end piece begins |
| Battery (34 x 62 x 5.3 mm) to the back | 0.65 |
| Memory card, pushed in, to the end of the shell | 0.67 inside |
| Display to the window, for a clear lens | 0.95 |
| Click Wheel's adapter to the curved side wall at 7 mm height | 0.63 |
| Click Wheel's adapter to the back | 1.15 |
| Click Wheel's cable, round the end of the board | 1.20 |

**Where the numbers come from.** Apple published only the outside: 91.4 x 50.8 mm, and 12.7 mm (first generation) or 13.7 mm (second) thick. The inside is measured from PartsPlusPods' caliper-made [1:1 model of the shell](https://www.thingiverse.com/thing:6886002), a hobby replica that is 0.1 to 0.4 mm bigger outside than Apple's figures. A real shell may differ by a few tenths, which is as much as the tightest gaps, so **test a real one before ordering**.

What it takes to use a shell:

- **A second-generation mini.** The first generation is about 1 mm thinner. The 5 mm battery would not fit; use one of about 4 mm.
- **Your own end pieces.** Apple's plastic ones do not match this board. The top one needs holes for the headphone jack and hold switch. The bottom one needs the card slot and an opening of about 12.5 x 6.6 mm for USB, because the socket sits 1.5 mm inside the shell and the plug has to reach in.
- **An original Click Wheel module**, in its own place: the slot between the shell's front and its side rails. I know its outline from photographs, to about 1 mm, but not its thickness. The slot is 2.55 mm deep, and the board starts 0.5 mm behind it.
- **A slightly cropped picture.** The shell's window hides about 7 rows of pixels at the top and bottom. The menus stay 10 rows clear.

## What changed from the original plan, and why

| Area | Original plan | This board | Reason |
|---|---|---|---|
| MCU | STM32H743, 480 MHz | **STM32U5A5ZJ**, 160 MHz | The H743 only does 480 Mbit/s USB with an external ULPI PHY. Without one it is 12 Mbit/s, so filling 512 GB takes about 6 days. The U5A5 has the high-speed PHY built in, 2.5 MB RAM for long track buffers, and draws a fraction of the current. |
| DAC / amp | ES9038Q2M "DAC/Headphone Amp" | **CS43131** | The ES9038Q2M has no headphone amplifier and the plan listed none, so it could not drive headphones. The CS43131 is a 130 dB DAC with a ground-centred 2 Vrms Class-H amp inside. |
| Audio clocks | Two CCHD-575 oscillators, MCU as master | One 22.5792 MHz crystal, **DAC as master** | Jitter is set at the converter, so the MCU clock stops mattering. 48 kHz-family rates use the DAC's PLL. |
| Output parts | WIMA film caps, common-mode chokes | None | The output is already ground-centred. Series parts would only add distortion and size. |
| Grounding | Ferrite-split analog/digital ground | One solid plane | Split planes make signals cross gaps. Placement plus a Kelvin return from the jack does the job. |
| Charger | BQ25616 "USB-C PD" | **BQ25622** (I2C, power path) + MAX17048 | The BQ25616 is not a PD controller. The 1200 mAh cell charges at 0.8 A, so plain 5 V USB-C is enough. |
| Rails | 3.3 V buck + 1.2 V core LDO | 3x **TPS63900** buck-boost (75 nA idle) + 1.8 V LDO for DAC analog | The MCU makes its own core rail. A buck cannot hold 3.3 V to the end of the battery. |
| Display | LS013B7DH03, 1.28", 128x128 mono | **ER-TFT1.69-3**, 1.69", 280x240 landscape, colour IPS | In stock at $3.74 when chosen. The closest low-power Sharp panel (LS018B7DH02) had no distributor stock. The cost is a backlight, about 45 mA, so the screen times out. |
| Wheel | IQS550 square trackpad | **Original iPod mini Click Wheel** (second generation) | The real feel and click, and nothing to tune. It finds the finger itself and reports position and buttons over two wires. |
| Storage | 512 GB to 4 TB, FAT32 | microSD up to 2 TB, **exFAT** | SDXC ends at 2 TB. 4 TB needs SDUC, which this MCU does not support. |
| PCB material | Isola IS410 | Standard FR-4 | Nothing here is fast enough to need it. |

No Bluetooth: it would put an antenna inside an aluminium shell and add radio certification.

## Pin map (firmware)

| Function | Pins |
|---|---|
| Audio, SAI2 block B **slave**, 1.8 V bank | SCK PG2, FS PG3, SD PG5 |
| DAC control, 1.8 V bank | I2C3 PG7/PG8 (address 0x30), INT PG6; RESET PD15 (3.3 V) |
| microSD, SDMMC1 4-bit | D0-D3 PC8-PC11, CLK PC12, CMD PD2, detect PD1, power enable PD0 |
| USB HS | PA11 / PA12, needs the 16 MHz HSE |
| Display | SPI1: SCK PE13, MOSI PE15; CS PE12 (active low), D/C PE14, reset PE11, tearing signal PE10; backlight PWM PB10 (TIM2_CH3) |
| Charger and gauge bus | I2C1 PB8/PB9: BQ25622 0x6B, MAX17048 0x36 |
| Click Wheel | SPI3 as **slave**: clock PB3, data PB5; CFG PB6, power enable PB7; spare CMD PB4, BTN PE0 |
| Hold switch (active low, internal pull-up) | PF11 |
| Power | 1.8 V enable PE4, 4 V backlight enable PE5, charger INT PE2, charger power-good PE6, gauge alert PF8 |
| USB-C current sense (ADC) | CC1 PC2, CC2 PC3 |

The firmware's copy of this table is [`board_config.h`](../include/nuno/board_config.h).

Bring-up order for the DAC: battery rail is always present, set PE4 high, wait 5 ms, then release PD15.

The Click Wheel needs PB3, so there is no SWO trace output on J6. Flashing and debugging work as usual.

There is no hardware power button. To force a full power cycle, **unplug USB**, open the case and short TP7 (QON) to TP6 (GND) for about 12 s. [U3 ignores this reset while USB supplies power](https://www.ti.com/lit/ds/symlink/bq25622.pdf#page=51) with the default register settings.

## Connecting the Click Wheel

The wheel's data format is well documented, by [Rockbox](https://github.com/Rockbox/rockbox/blob/master/firmware/target/arm/ipod/button-clickwheel.c) and by [people who have decoded it](https://github.com/Gigahawk/clickwheel_reverse_eng). **The socket its flat cable plugs into and the order of its pins are not**: I found no published source for either. So the board does not guess. The cable comes round the bottom left corner, where the board is stepped back 1.2 mm, to eight labelled pads (J7):

| J7 | Name | Use |
|---:|---|---|
| 1 | 3V3 | Switched supply through F1, a 35 mA fuse. Off while Hold is on |
| 2, 8 | GND | |
| 3 | CLK | Clock **from** the wheel, about 55 kHz, idles high |
| 4 | DATA | Data **from** the wheel, 32-bit words, lowest bit first |
| 5 | CFG | High: the wheel only reports touches and presses. Low: it reports all the time |
| 6 | CMD | Commands to the wheel. Not used, pulled low |
| 7 | BTN | On some iPod wheels, a pulse when Menu or the centre is pressed. Not used |

The pads are 1.27 mm apart. Solder on wires or an adapter board with half-holes along its top edge. Allow up to **10.2 × 5 mm** for the adapter and **7 mm total height** from the back face of the main board, including the socket and plugged-in cable. The curved side wall cuts into the space near J7. Keep the original cable, because the centre button's switch is part of it.

To find the pin order you need a second-generation wheel and its socket, which can come from a dead logic board:

1. Find ground: the pin with continuity to the logic board's shield or USB ground.
2. On a working iPod, find the 3.3 V pin and the two lines that burst when you touch the wheel. The one with even pulses is CLK, the other DATA.
3. Confirm supply polarity and the pin order before applying power. Test the wheel separately on a current-limited 3.3 V bench supply, starting at 20 mA. Measure inrush, active and idle current before connecting it to J7. If the supply hits its limit, investigate before proceeding.

F1 is a [Schurter 3-124-964](https://www.schurter.com/en/datasheet/USL_0603) in series with the supply. Its typical cold resistance is 7.3 Ω. A sustained short opens the fuse, which must then be replaced. Current can exceed the 35 mA rating before the fuse opens. At 87.5 mA the specified maximum pre-arcing time is 5 s. F1 and the 220 Ω series resistors on the signals cannot guarantee protection against a reversed supply or swapped wires.

C84 (1 nF on CT) sets how fast U12 turns on. Using [TI's 3.6 V slew rate and inrush equations](https://www.ti.com/lit/ds/symlink/tps22917.pdf#page=18) gives an estimated 2.1 mA to charge the board's capacitors (1.1 µF at C85 and C86 × 1.9 mV/µs). Verify the combined startup pulse and steady current against the fuse's time-current and temperature curves before fitting the wheel.

A **first-generation** wheel works differently and will not do.

## Board stack

| Layer | Use |
|---|---|
| F.Cu | Signals and ground. No parts: the display and the Click Wheel lie on it |
| In1 | Ground |
| In2 | 3.3 V and battery rail; ground at the bottom end |
| In3 | Signals, referenced to In2 and In4. The microSD lines cross a gap in In2; the firmware runs cards at 24 MHz, not 50, to leave margin for that |
| In4 | Ground, unbroken |
| B.Cu | Every component |

USB is a 0.15 / 0.15 mm pair on B.Cu over In4, calculated at roughly 90 ohm for a 0.1 mm dielectric. Ask the fab to confirm it against their real stackup.

## Fitting the display

1. The panel lies over the front of the board on 0.5 mm foam. Cut the foam away where the cable runs: roughly the first 10 mm from the left edge, 13 to 26 mm from the top.
2. Fold the cable back under the panel at its edge and lay it flat in that gap.
3. Drop it through the slot in the board and loop it back into J4 on the rear. Because it folds twice, J4 pin *n* meets display pin 13 - *n*. J4 has contacts on both sides, so either face of the cable works.
4. Keep the panel's two backlight solder joints flat; they sit in the same gap.

The panel's front ends up about 2.1 mm above the board, 0.85 mm more than rev A. Its picture corners are rounded by about 5 mm, and the UI keeps text clear of them.

## Before you order

1. **Order it with these options:** 6 layers, 1.0 mm FR-4, ENIG, 0.2 mm minimum hole, 90 ohm USB pair, and **filled and capped vias (POFV, IPC-4761 type VII)**. Many vias sit inside solder pads. Left open, they would drain solder and cause bad joints.
2. **Buy the display, and spares.** Get the ER-TFT1.69-3 version. Other makers sell the same size panel, but the one pinout I compared was wired differently.
3. **Get a second-generation Click Wheel and measure it.** Check thickness, cable position (expected centre 16 mm left of centre, give or take 1 mm), socket, pin order and [current draw](#connecting-the-click-wheel).
4. **Try the outline in a real shell.** Print it at 1:1 on stiff card and slide it in; see [the fit](#fit-in-an-ipod-mini-shell). Check the depth too: the display needs about 2.1 mm in front of the board. I could not confirm the headphone jack's height, so measure one; up to 8.1 mm fits.
5. **Keep the front flat.** The wheel sits on a metal plate about 0.5 mm in front of the board. Nothing may stand proud there, so have the USB socket's four legs soldered flush (they are 0.95 mm long, the board is 1.0 mm), and put an insulating sheet such as 0.05 mm Kapton under the wheel.
6. **Give the fab the passives list.** Resistors and capacitors in the BOM have values, sizes and ratings but no manufacturer part numbers.
7. **Check that battery polarity matches J5**: 1 = +, 2 = NTC (10k 103AT), 3 = -. There is no standard for JST-SH battery leads.
8. **Get your own USB IDs** if anyone else will use the player. The firmware uses a shared test ID (0x1209:0x0001).
9. Confirm every part number is orderable, and have someone who builds boards review the design. A 5-piece run with assembly is the sensible first order.

## Firmware

The firmware in this repository targets this board; the [main README](../README.md#firmware) covers building it. It compiles and links for the STM32U5A5, and its chip drivers are tested on a computer against models written from the datasheets. **It has never run on hardware.** Expect to check these first:

- **USB input current.** With a low battery and a current-limited source advertising default USB current, measure VBUS current at startup and during a quick reconnect while scanning music. In standby the firmware caps USB input at 500 mA. Check that it restores this limit when switching off on a high-current charger and after each change on `CHG_PG_N`. [U3 resets this setting on disconnect](https://www.ti.com/lit/ds/symlink/bq25622.pdf#page=44), and R3 alone permits about 1.5 A before firmware takes control.
- **microSD power.** On a cold start with a card inserted, trigger on `SD_PWR_EN` and scope `+3V3_SD` at C71. Check that the rail settles near 3.3 V before the first SD clock. C73 connects CT to VIN to set the rise time of [U10](https://www.ti.com/lit/ds/symlink/tps22917.pdf#page=15).
- **Display orientation.** If the picture is upside down, change `MADCTL_LANDSCAPE` in `st7789.c` from 0xA0 to 0x60. Contrast is at the controller's defaults.
- **Click Wheel** (`src/platform/wheel_link.c`, `src/drivers/apple_wheel/`). If nothing happens, look for the clock on J7 pin 3 while you touch the wheel. If there is one but the menus do not move, compare the words with the ones in `apple_wheel.c`.
- **Switched off** (`src/platform/standby.c`). The wheel stays powered so it can report a press. Sliding Hold on cuts wheel power. **Measure the wheel's idle current.** A draw of 1 mA would empty the battery in about six weeks. On battery the firmware checks the gauge on wake and at least once a minute. It retries after one second if it cannot set the alert or read the gauge. Below 3% or 3.2 V, or after three consecutive failed reads, it asks U3 to disconnect the battery. Plug in USB to restart.
- **Deep sleep** (`src/platform/sleep.c`). If the player freezes about a second after the screen goes dark, look here. ST's workarounds for this chip's known sleep faults (errata ES0553, 2.2.13 and 2.12.1) are in. To rule it out, make `Sleep_SuppressTicks()` return at once.
- **USB** (`src/platform/usb_drive.c`). The drive has been tested against a simulated computer, but the port's power-up sequence and the 480 Mbit/s signal have not been tested at all.

## Rebuilding

The first time you open KiCad, accept the default library tables. Without them its checks report hundreds of "library not found" warnings.

The `gen/` scripts created this project; `design.py` holds every part and net, `place.py` every position. **Once you edit the project in KiCad, stop using them: they overwrite it.**

```bash
hardware/gen/build.sh        # library, schematic, board, autoroute, fab files (needs KiCad 10 and the Freerouting 2.6 CLI)
hardware/gen/build.sh fab    # only re-export fab files after you edit the board in KiCad
```
