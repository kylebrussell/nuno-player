# Nuno Disc Ripper: housing

A 3D-printed desktop dock. It holds a slim laptop CD drive, the main board, and a leaning cradle for
the player.

![The dock with a player in it](housing.png)

**Nobody has built one yet.** It has only been checked on a computer. Measure the parts below before
you print, print the cradle first, and have someone qualified check the design before you rely on it.

- `stl/`: one file for each printed part, already turned the right way up
- `nuno-disc-ripper.step`: the whole dock, for other CAD programs
- `source/`: the design files, in Partdown (from Claude's 3D Builds)

## Measure these first

Several sizes are guesses, or come from standards and not from a real part.

| Measure | Designed for | If yours differs |
|---|---|---|
| Drive height, without its front panel | 9.5 mm | For 12.7 mm, print `base_for_12.7mm_drive.stl` in place of `base.stl` |
| Drive's front panel | 128 mm wide, 9.5 mm tall | The opening is 130 mm wide. With the 9.5 mm base, it takes up to about 12 mm of height |
| Top of the drive, with any label | flat | The main board's front screws sit only 0.8 mm above it |
| Threaded holes in the drive's back | M2, 3.2 mm above the drive's underside | The bracket's slots allow a little up and down |
| USB-C plug, from its board's edge to its tip | 9.0 mm | Slides by 1 mm either way. If it's more than 1 mm out, change the cradle |
| Player | 51.2 x 13.9 mm, socket 1.5 mm inside the end | Change the cradle |
| Drive cable's USB plug | grip at most 33 mm long, with any stiff sleeve, and 16 x 7.4 mm | A longer one squashes the cable against the drive's plug |
| Drive cable | at most 4.5 mm thick, and flexible | Thinner is better: its first bend is tight (see [Drive cable](#drive-cable)) |
| Button on the main board | the printed cap reaches 18.5 mm above the underside of the base | Change `switch_top` in `button.part.txt` |

If the plug really is 9.0 mm long, don't set it higher than the middle: it would reach the bottom of
the player's socket before the player sits down.

## Print

Any filament printer with a 220 x 220 mm bed. **Use PETG for the top shell.** Its clips bend as they
snap in, by more than PLA is meant to take. PETG is the safer choice for the other parts too, and it's
what the strength estimates assume.

| Part | File | Walls | Infill | Which way up | About |
|---|---|---|---|---|---|
| Base | `base.stl` | 3 | 20% | underside down | 74 g |
| Top shell | `top_shell.stl` | 4 | 25% | outside down | 75 g |
| Cradle | `cradle.stl` | 5 | 40% | foot down | 47 g |
| Plug clamp | `plug_clamp.stl` | 4 | 100% | flat | 1 g |
| Button | `button.stl` | 3 | 100% | top down | 1 g |
| Light bar | `light_bar.stl` | 2 | 100% | as it comes, in clear or white | 1 g |

0.4 mm nozzle, 0.2 mm layers (0.12 mm for the button), no supports. The top shell's outside lies on the bed, so a textured sheet
gives it an even, matte finish.

## Buy

| Number | Part |
|---|---|
| 3 | M2 x 5 pan head screw with a washer (drive). Longer ones can damage the drive |
| 2 | M2 x 8 pan head screw, and 2 M2 nuts (plug board) |
| 4 | M2.5 x 6 pan head screw (main board) |
| 4 | M3 x 5 countersunk screw (cradle) |
| 2 | M3 x 12 pan head screw (closes the case) |
| 4 | Self-adhesive silicone foot, 12 mm across, 3 mm tall |
| 1 | Steel plate, 100 x 80 x 2 mm, with thin double-sided tape |
| | Self-adhesive felt, 1 mm |
| 1 | 12-way flat cable, 0.5 mm pitch, about 50 mm |
| 1 | Slimline SATA to USB-A cable, 20 to 30 cm, thin and flexible, with a USB grip of at most 33 mm |

The M2.5 and M3 screws cut their own thread in the plastic. Stop as soon as they're snug. The plug
board's screws need a size 0 screwdriver with a thin shaft (3 mm or less) at least 40 mm long.

**Don't leave out the steel plate.** It's what keeps the dock from tipping easily.

## Put it together

1. Stick the four feet under the base.
2. Plug the SATA end of the cable into the drive. There's no room to do it later.
3. Lay the drive in the base and fix it with the three M2 x 5 screws, through the air slots at the back.
   Leave them loose, slide the tray out and in, then tighten.
4. Turn the top shell face down. Tape the light bar in, and drop the button in with its notch at the
   screw post.
5. Tape the steel plate between the corner marks.
6. Stick felt on the cradle's floor (open side to the front) and back rest.
7. Press the two M2 nuts into the plug clamp.
8. Put the flat cable in the plug board. Slide the board up into the cradle from below, then the clamp
   in front of it. Start the two M2 x 8 screws from behind, and leave them loose.
9. Feed the flat cable down through the top shell. Fix the cradle with the four M3 x 5 screws from inside.
10. Put the flat cable in the main board, then fix the board with the four M2.5 x 6 screws. Check that
    the button clicks.
11. Plug the drive's USB cable into the main board. Lead the cable behind the USB plug and round the
    right-hand side of the main board, as seen from the front. Lay the spare flat over the drive, away
    from the clips at the sides.
12. Lower the top shell on, back edge first, and press until the four clips snap. If it won't close,
    a cable is in the way.
13. Put in the two M3 x 12 screws from underneath, at the back.
14. Stand the player in the cradle so that it rests on the felt with the plug home. Then tighten the two
    plug screws from behind.

## Using it

- **Hold the dock down when you lift the player off.** The dock starts to lift at about 3 N (300 g of
  pull), and a USB-C plug can hold on harder than that.
- **Don't push the player backwards.** With the steel plate, the dock tips at about 3 to 4 N at the
  player's top. Without it, that's about 2 N.
- **Hold the tray from below as you press a disc on.** The open tray doesn't tip the dock by itself, but
  pressing down on its end does, at about 3 to 4 N.

## What was checked

All of this is calculation, for one well-made print in PETG.

- **Fit:** nothing touches that shouldn't, with the tray anywhere from shut to open and the player anywhere
  from seated to lifted off. The same goes for a 12.7 mm drive.
- **Plug:** it lines up with the player's socket at the 12 degree lean, as long as both are the sizes above.
- **Drive cable:** there's a way through for a 4 to 5 mm cable, but only a tight one. See below.
- **Cradle:** with a 30 N shove backwards at the player's top, it should bend about 1.5 mm, and take about
  2.6 times that shove before it gives way. A poorly bonded print could break at slightly less than that shove.
- **Top shell under the cradle:** it should bend about 2 mm, and take about 2.1 times the shove. A poorly
  bonded print could break at about three quarters of the shove. The dock would tip long before either.

### Drive cable

The USB plug points at the drive's own plug, so the cable has to turn back on itself in a small space.
This is the gentlest bend that fits, measured on the inside of the bend, with a 9.5 mm drive and both
ends of the cable in place. It leaves no spare room, and is good to about 0.3 mm:

| Cable thickness | 34.5 mm grip | 33 mm grip | 26 mm grip |
|---|---|---|---|
| 4.0 mm | 4.0 mm | 4.0 mm | 4.5 mm |
| 4.5 mm | 3.4 mm | 3.6 mm | 4.2 mm |
| 5.0 mm | 3.0 mm | 3.2 mm | 4.0 mm |

- **33 mm is the longest grip to use.** A 34.5 mm one goes in, but a 4.5 or 5 mm cable then has to bend
  a little more sharply. A shorter grip helps only slightly, because the space behind the drive is the limit.
- **It's a tight bend at any length,** about as tight as the cable is thick. Cable makers usually ask for
  much gentler ones, so choose a thin, soft cable and try the bend before you buy several.
- **The cable can't pass on the left** with a 9.5 mm drive, unless it's thinner than about 3 mm.
- **A 12.7 mm drive leaves more room,** about 8 mm inside the bend, if its connector sits at the same height.

The cable, its plugs and the drive's connector are all guessed sizes. Nobody has measured real ones.

Not checked: drops, heat, the clips after many openings, noise from the drive, and real cables.
