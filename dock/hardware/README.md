# Nuno Disc Ripper boards, rev A

Two boards. The **main board** (96 x 61 mm, 4 layers, 1.6 mm) takes USB-C power, runs the CD drive and the player, and holds the processor, button and lights. The **plug board** (20 x 16 mm, 4 layers, 0.8 mm) carries the USB-C plug the player sits on. A flat cable joins them.

KiCad 10 projects: [`nuno-dock/`](nuno-dock) and [`nuno-dock-plug/`](nuno-dock-plug). Manufacturing files are in [`fab/`](fab), with schematics as PDF ([main](fab/nuno-dock/nuno-dock-schematic.pdf), [plug](fab/nuno-dock-plug/nuno-dock-plug-schematic.pdf)). The circuit, pin map and positions come from [DESIGN.md](../DESIGN.md).

**Status: designed, not built.** Both pass KiCad's electrical and design rule checks, and the pin map matches DESIGN.md. Nobody has fabricated, assembled or powered one. Read [Before you order](#before-you-order) first.

| Main board, top | Main board, underside |
|---|---|
| ![Main board from above](images/nuno-dock-top.png) | ![Main board from below](images/nuno-dock-bottom.png) |

| Plug board, front | Plug board, back |
|---|---|
| ![Plug board, front](images/nuno-dock-plug-top.png) | ![Plug board, back](images/nuno-dock-plug-bottom.png) |

(The USB-C plug, USB-A socket, 5 V inductor, button and lights have no 3D model in KiCad, so the renders show only their pads. The STEP files leave them out too.)

## How it works

| Block | Parts | Notes |
|---|---|---|
| Power in | J1, U1 HUSB238, D6 | Asks a USB-C charger for 9 V. The processor can read and change the request over I2C |
| 5.1 V | U2 TPS62130 | 3 A. Feeds the drive, the player and the lights |
| 3.3 V | U3 TLV62569 | Processor and hub |
| Drive port | U4 TPS25221, J2 | 2.7 A limit. 122 uF on the output for the spin-up peak |
| Player port | U5 TPS25221, J3 | About 1.65 A limit. Switch it on only once the player shows on `CC_SENSE` |
| Hub | U7 USB2514B | Port 1 drive, port 2 player, 3 and 4 disabled. Held in reset until the firmware releases it |
| Processor | U6 STM32U5A5RJT6Q | Same family as the player, with the same power, crystal and USB circuits |
| Front | SW1, D1 to D5, U8 | U8 lifts the lights' data line to 5 V |

`CC_SENSE` offers the player 500 mA through R16. Driving `CC_1A5` high adds R17 and offers 1.5 A.

[`gen/check_dims.py`](gen/check_dims.py) compares both boards with DESIGN.md on every build: size, holes, connectors, button, lights, part heights, both ends of the flat cable, and the processor's pins. It also checks the pins that the firmware uses.

## Assembly

- **Flat cable:** 12-way, 0.5 mm pitch, about 50 mm. Same-side or opposite-side contacts both work, because the sockets have contacts on both faces.
- **Plug board:** the side marked FRONT, with the flat cable socket, faces the front of the case. Turned round, the cable connects in reverse order: 5 V and ground still match, but the data and CC lines do not, so the dock would never detect the player.
- **Main board screws:** the drive's top is 2.2 mm below the board. At the two front holes, nothing under the board may be taller than about 1.8 mm.

## Board stack

| Layer | Main board | Plug board |
|---|---|---|
| F.Cu | Parts, signals, power areas, ground | J4, 5 V area, ground |
| In1 | Ground, unbroken | Ground |
| In2 | 3.3 V and 5 V | Ground |
| B.Cu | A few signals, ground, J2 | USB pair, J5, ground |

The USB pairs are 0.15 mm wide with a 0.15 mm gap. I calculated 89 ohm (target 90) for JLCPCB's JLC04161H-3313 stackup on the main board and JLC04081H-3313 on the plug board: 0.099 mm of 3313 prepreg under the outer layers. On the more common 7628 stackup the same tracks would be well off, so name the stackup when you order.

## Before you order

1. **Order the main board as:** 4 layers, 1.6 mm, stackup JLC04161H-3313 or equivalent, 90 ohm USB pairs, 0.2 mm minimum hole. No vias sit in solder pads outside the chips' thermal pads, so filled vias are not needed.
2. **Order the plug board separately at 0.8 mm**, stackup JLC04081H-3313. The plug clips over the board's edge and Molex recommends exactly that thickness. I wrote both stackups' core thicknesses from memory; have the fab confirm them.
3. **Measure the USB-C plug.** DESIGN.md assumes it reaches 9.0 mm past the plug board's edge. I could not read the maker's drawing.
4. **Check J2 with your drive.** This USB-A socket is rated at 1.5 A per contact, and a drive can briefly draw 1.6 to 1.8 A while the disc spins up. Short peaks should be fine, but feel for warmth on the first board. I could not confirm its 7.0 mm height either.
5. **Confirm these part numbers and sizes:** Hynetek HUSB238_002DD (stock), XKB TS-1187A-B-A-B (the 1.5 mm height, which the case button depends on), Opsco SK6812MINI, NDK NX2016SA in 16 and 24 MHz with 8 pF load, KEMET T520B107M006ATE040, Coilcraft XFL4020-222MEB, Nexperia 74AHCT1G125GV,125, and any SMF12A.
6. **Give the fab the passives list.** Resistors and capacitors have values, sizes and ratings but no part numbers.
7. Have someone who builds boards review the design. A 5-piece run with assembly is the sensible first order.

**On the first board:** power it from a current-limited supply with no drive or player attached. Check 5 V and 3.3 V on the test pads (TP2 and TP3), then flash it through J6 or the SWDIO, SWCLK and NRST pads. Connect the drive, and last the player.

## Rebuilding

The `gen/` scripts created both projects: `design.py` holds every part and net, `place.py` every position. They reuse the player's scripts in [`hardware/gen/`](../../hardware/gen). **Once you edit a project in KiCad, stop using them: they overwrite it.**

```bash
dock/hardware/gen/build.sh        # both boards: schematic, layout, autoroute, checks, fab files (needs KiCad 10 and the Freerouting 2.6 CLI)
dock/hardware/gen/build.sh fab    # only re-check and re-export after you edit a board in KiCad
```

The autorouter takes a slightly different path each time, so a full rebuild changes the copper even when nothing else changed. The checks run every time and stop the build if anything fails.
