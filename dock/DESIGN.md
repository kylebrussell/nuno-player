# Nuno Disc Ripper: shared design

The numbers and names that the board, housing, firmware, player and desktop tool all rely on.
Change something here first, then in every part that uses it.

## How it works

1. Stand the player in the cradle. The dock charges it and sees its card as a USB drive.
2. Put a CD in. The dock reads it, checks it, and writes tagged FLAC files to the player's card.
3. The disc comes out when it is done. Lift the player off and play.

The dock is the USB host. The drive and the player are both ordinary USB drives behind a hub, so the
player needs no new hardware and any USB CD drive can stand in for the built-in one.

```
USB-C charger -> HUSB238 (asks for 9 V) -> TPS62130 -> 5 V -> TPS25221 -> drive (USB-A socket)
                                                        \--> TPS25221 -> player (USB-C plug)
                                                        \--> 3.3 V -> STM32U5A5 -> USB2514B hub -> drive, player
```

## Bought parts that set the shape

| Part | What matters |
|---|---|
| Slim SATA tray-load CD/DVD drive, 9.5 mm | 128.0 W x 126.1 D (behind the bezel) x 9.5 H (+0.5), SFF-8552 |
| Slimline SATA (7+6 pin) to USB-A cable | sold for laptop drives; plugs into the rear of the drive. At most 4.5 mm thick, USB grip at most 33 mm long |
| 12-way 0.5 mm flat cable, about 50 mm | joins the main board and the plug board |

## Coordinates

Millimetres. X to the right seen from the front, Y towards the back, Z up.
X = 0 is the middle, Y = 0 the front face of the case, Z = 0 the underside of the base (feet are extra).

| Thing | X | Y | Z |
|---|---|---|---|
| Case, without the cradle | -70 .. 70 | 0 .. 166 | 0 .. 23.6 |
| Base thickness / walls / deck | | | 2.4 / 2.4 / 21.2 .. 23.6 |
| Drive body | -64 .. 64 | 6.5 .. 132.6 | 3.2 .. 13.2 |
| Drive bezel (the drive's own), opening 130 x 12 | -64 .. 64 | 0 .. 6.5 | |
| Drive's SATA connector, centre | -42.75 | 132.6 | |
| Drive's rear M2 holes | -11.4, 1.1, 33.4 | 132.6 | 6.4 |
| Room for the cable's plug | -64 .. -20 | 132.6 .. 163 | 2.4 .. 15 |
| Room for spare cable, above the drive | -64 .. 64 | 10 .. 98 | 13.6 .. 21.2 |
| Main board, 96 x 61 x 1.6 | -48 .. 48 | 101 .. 162 | 15.4 .. 17.0 |
| Main board holes, M2.5 | -44, 44 | 105, 158 | bosses down from the deck |
| J1 USB-C power in, top side, faces back; opening 13 x 7.35 | 32 | face at 162.4 | centre 18.65 |
| J2 USB-A to the drive, underside, opens towards -X | body 12.5 .. 26.5 | centre 149 | 8.4 .. 15.4 |
| J3 flat cable, top side, cable enters from the front | 0 | 146 | |
| SW1 button, top side | -36 | 108 | |
| D1..D5 progress lights, top side | -16, -8, 0, 8, 16 | 108 | |

Nothing on the underside of the main board in front of Y = 135 (the drive is there), except solder
joints up to 1.5 mm. Parts on the top side are at most 3.6 mm tall.

### Cradle and plug board

The player stands on its USB end and leans back 12 degrees. Its shell is 51.2 x 13.9 mm (rounded sides,
see `hardware/gen/shell.py`) and 91.5 tall. Its USB socket is on the centre line, 0.42 mm in front of
the middle of its thickness, and recessed 1.5 mm behind an opening of 12.5 x 6.6 mm.

| Thing | Value |
|---|---|
| Seat (where the shell's lower edge rests), at the plug's axis | Y 132, Z 40 |
| Lean | 12 degrees, top towards the back |
| Front lip above the seat | at most 8 mm, or it covers the Click Wheel |
| Plug tip above the seat | 7.7 (6.2 in the socket + 1.5 recess) |
| Plug: length past its board's edge | 9.0, not confirmed: the maker's drawing could not be read |
| So the plug board's top edge is | 1.3 below the seat, adjustable by +-1 |
| Plug board | 20 wide x 16 tall x 0.8 thick, plug centred on the top edge |
| Plug board holes, 2.2 mm | 7.25 either side of the middle, 6 below the top edge |
| J4 flat cable on the plug board | centred, at its lower edge, cable leaves downwards |

The housing carries the player's weight and any knocks. The plug board only floats in its slot.

## Circuit

| Ref | Part | Job |
|---|---|---|
| J1 | GCT USB4105 | power in |
| U1 | HUSB238_002DD | asks a USB-C charger for 9 V, 1.75 A or more (VSET 6.04k, ISET 7.5k); I2C 0x08 |
| U2 | TPS62130RGT | 5.1 V, 3 A |
| U3 | TLV62569PDDC | 3.3 V |
| U4 | TPS25221DBV, 20k | drive power, 2.7 A limit |
| U5 | TPS25221DBV, 33k | player power, about 1.65 A limit |
| U6 | STM32U5A5RJT6Q | runs everything; 16 MHz crystal |
| U7 | USB2514B-I/M2 | hub; port 1 drive, port 2 player, 3 and 4 off; 24 MHz crystal |
| U8 | 74AHCT1G125 | lifts the light data to 5 V |
| U9 | TPD4E05U06DQA | static protection on the plug's lines |
| D1..D5 | SK6812MINI | progress and status |
| J3, J4 | Hirose FH34SRJ-12S-0.5SH | flat cable |
| J5 | Molex 105444-0001 | USB-C plug on the plug board |

Flat cable, both ends: `1 V, 2 V, 3 G, 4 D+, 5 D-, 6 G, 7 G, 8 CC, 9 nc, 10 G, 11 V, 12 V`.
Turned round, power still meets power and ground still meets ground.

### Processor pins

| Pin | Net | Use |
|---|---|---|
| PA0 | VIN_SENSE | ADC1_IN5, input voltage through 100k / 16.9k |
| PA1 | CC_SENSE | ADC1_IN6, the player's CC line |
| PA2, PA3 | DBG_TX, DBG_RX | USART2, test pads |
| PA7 | LED_DATA | SPI1 MOSI |
| PA11, PA12 | USB_DM, USB_DP | to the hub |
| PA13, PA14 | SWDIO, SWCLK | |
| PB6, PB7 | SCL, SDA | HUSB238 |
| PC0 | DRIVE_EN | high = on |
| PC1 | DRIVE_FAULT_N | |
| PC2 | PLAYER_EN | high = on |
| PC3 | PLAYER_FAULT_N | |
| PC4 | not on this package | |
| PC6 | HUB_RESET_N | |
| PC7 | CC_1A5 | high = offer 1.5 A (18k), floating = 500 mA (36k alone) |
| PC8 | PG_5V | |
| PC9 | BUTTON_N | |
| PH3 | BOOT0 | 10k to ground |

Both power switches are off until the firmware turns them on (pull-downs on the enables).

## On the player's card

| Path | What |
|---|---|
| `/Music/<album artist>/<album>/<NN> <title>.flac` | finished music; a set of discs uses `<D>-<NN> <title>.flac` |
| `/.nuno/copying/<disc id>/album/` | the songs of an unfinished copy, under their final names |
| `/.nuno/copying/<disc id>/progress.txt` | what that copy is, and how far it got |
| `/.nuno/rips/<disc id>.txt` | the log of a finished disc: what was copied and how well it went |
| `/.nuno/names.db` | disc names, made by the desktop tool |
| `/.nuno/dock.ini` | settings |
| `/.nuno/dock.bin` | new dock firmware, if any |

## Copying

The dock copies a disc into a hidden folder and then moves the whole album into `/Music` in one step.
The player and the dock both skip that folder when they look for music. Four rules hold everywhere:

1. The dock never changes or overwrites a file in `/Music`. It moves finished music in, and removes its
   own old songs once the new ones are in place.
2. Everything in the hidden folder is the dock's. Until the album is ready, it can be deleted without
   losing any music.
3. If a name is taken, use the next one: "Album (2)".
4. A failed read proves nothing. If the card doesn't answer, the dock stops and deletes nothing.

### Before a copy

1. Finish every copy that is ready, whichever disc it belongs to, and delete what is left of others. If
   that fails for another disc, this one can still be copied.
2. If the button is held, throw away this disc's unfinished copy and copy all of it.
3. If there is an unfinished fresh copy, go on with it.
4. If every song is there already, whoever put it there, say "Already on this nuno" and copy nothing.
5. If there is an unfinished copy, go on with it under the names it started with. If no song was saved, or
   the album was renamed meanwhile, start over.
6. If the log has missing songs, copy only those, under the names the album has by then. Otherwise copy
   the whole disc.

If the card is too full, the dock deletes unfinished copies of other discs until there is room, except
those that are ready. Those discs can be copied again.

A song in step 4 counts by its disc ID and number. Tag names can be in any case, and `2`, `02` and `2/12`
are the same number. The sound isn't compared, and songs without a disc ID don't count. The dock looks
where the log says, and in each folder that it would have used.

### Progress and log

Both files start with the same lines: `disc`, `freedb`, `accuraterip`, `toc`, `first`, `drive`, `offset`,
`check`, `names`, `artist`, `album`, and `year`, `genre`, `discnumber D TOTAL` if known. Each song has
`performer N NAME` if that isn't the album's artist, and one of these:

| Line | Meaning |
|---|---|
| `title N T` | its name |
| `track N ... md5 SUM ... file F` | it is there. `SUM` is the checksum of the sound that every FLAC file has in its first block |
| `missing N title T` | the dock has no copy of this song. It couldn't read it, or somebody supplied it |

`spot N FIRST COUNT` is a damaged range, in sectors from the start of that song. The total of doubtful
sectors includes those lost entirely. A log also has `folder F` and `gain G PEAK` for the album, and ends
with `complete`. Without that line, or without one for each song, it is damaged.

During a rename the desktop program can add `moving-cover N CRC NAME` to the log. The original
picture is beside song N. If the move stops, the program checks its filename and CRC32 before
moving it on the next try. Once the picture moves, the next log update removes this line.

`progress.txt` starts with `nuno-copy 1` and only ever grows. The last line can be half a line, which
doesn't count. The dock marks it with `#` before appending another line. After the names it has:

| Line | Meaning |
|---|---|
| `fresh` | the button was held |
| `adding F` | only the missing songs, for the album in that folder |
| `begin` | all of the above is there. Without it, the copy never started |
| `track ... file NAME` | this song is saved in `album/`. With a whole path, it was in the album before |
| `missing N title T` | cancels any earlier `track` line for this song, for example if somebody has since supplied it |
| `ready GAIN PEAK CRC` | every song has been tried. From here the dock only goes forwards. `CRC` is that of the log that it replaces, 0 for none |
| `to F` | the folder that `album/` is about to become |
| `song N to F` | the same for a missing song that gets added |

The dock deletes and rereads a hidden song if its line is missing or its checksum doesn't match.
A new `track` or `missing` line cancels an earlier `ready` until the dock finishes tagging the album again.
If the progress file contains characters that a name can't have, or has a `ready` line with a damaged
header, the dock leaves that copy alone and uses another hidden folder, `<disc id>-2`.

### When every song has been tried

1. If a fresh copy lacks a song that the old one has, stop here. The old album stays, the player says "Song
   3 can't be read. Old copy kept.", and the next try reads only that song.
2. Write the album's loudness into the songs. A new version of an album also gets a copy of its cover.
3. Add `ready`. Pick a free folder, add `to F`, and move `album/` there.
4. Remove the old version's songs, if there is one: those that are where the log says and still have the
   checksum in it. Then its cover, if nothing else is left and the new album has the same one, and its
   folders, if they are empty.
5. Write the log and delete the hidden folder.

Whatever this is cut off in, the next copy does the rest. A log that is not the one in the `ready` line
means that step 5 was reached. Step 4 can't touch the new album, however often it runs. If an old
song or the log can't be replaced, because it is read-only for example, the disc ends with a card error and
the dock tries again next time.

A cut can also leave the space of the song that was being written or deleted marked as used. A
computer's disk check gives it back.

**The move.** FAT and exFAT write the new name first and then remove the old one, so one folder can have
both. They lead to the same data, and deleting either would free what the other still needs. The dock
compares where they start and finishes the move by removing only the old name (`f_forget` in
`src/platform/fatfs/two_names.h`). This is why nothing in the hidden folder is deleted before its moves
are settled, and why the desktop tool doesn't delete a copy that is ready.

**A damaged log** can't say which files are ours, so the album counts as somebody else's: if it is whole, the
disc is "Already on this nuno", and holding the button leaves it alone and makes a copy in a folder of its own.

**Folders of a set.** Disc 2 goes to "Album (Disc 2)", so that each disc is one move. The player goes by the
tags and shows one album.

## What the dock tells the player

The player's USB drive accepts one extra SCSI command: `0xC1`, 512 bytes out, laid out as `RipStatus` in
`include/nuno/rip_status.h`. The player shows it in place of "Connected". Other drives never get it: the
dock checks for `nuno` in the drive's INQUIRY answer first.

The dock reports “Finishing” while it flushes and ejects the card. It sends the result over the
same USB connection after eject. The player clears that result when a new host configures the drive.
A disc with missing songs ends as `RIP_STAGE_DONE` with `unread` above zero. If the old copy was kept because
of them, it ends as `RIP_STAGE_FAILED`.

On a transfer timeout, the dock resets the USB host and hub before returning the buffer to the caller.
Both devices then enumerate again. Each time the encoder writes a full buffer, the dock syncs the
file before asking the drive for more audio. The next copy can then delete an interrupted song with all
its space.

## When the CD drive stops answering

That is no fault of the player's card, so the dock doesn't report one. It restarts the drive, tells the
player "Reading the disc" meanwhile, and resumes. `ReaderSilences` remembers where it happened until the
disc is changed, so the next try asks for less:

1. The first time in a song, that song is read sector by sector. Nothing is given up yet.
2. If a single sector does it, 23 sectors from there on become silence.
3. After 5 times in one song, that song is left out.
4. After 16 stops in total, 3 outside songs, or a minute waiting for the drive to come back, the dock gives up.

The smaller limit includes stops while checking readiness or clearing the drive's cache.
During startup the drive may alternate between "loading" and "no disc". Neither resets the
timer or the count. On short discs the reader tries alternate places away from known stalls
to clear the cache. If none works, the reader treats the next reading as possibly cached.

After a restart the dock can ask about the tray with GET EVENT STATUS NOTIFICATION when
the drive reports "no disc". A timeout disables that optional query until the dock restarts.
The dock's button can still open the tray. A second press during spin-up leaves a queued
eject in place if the drive refuses the command.

After 46 unreadable sectors in a row, the reader asks only for the last of each 23 until one can be read.
If a song starts like that and none of 16 places all over it can be read, the song is left out.
Silence added at a disc boundary to correct the drive offset doesn't count as readable audio.
