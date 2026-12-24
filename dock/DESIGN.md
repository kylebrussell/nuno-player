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
| `/Music/<album artist>/<album>/<NN> <title>.flac` | the music; a set of discs uses `<D>-<NN> <title>.flac` |
| `/.nuno/names.db` | disc names, made by the desktop tool |
| `/.nuno/rips/<disc id>.txt` | what was copied and how well it went |
| `/.nuno/rips/copying.tmp` | the song being written |
| `/.nuno/rips/new.tmp` | the next version of a log, until it takes the old one's place |
| `/.nuno/dock.ini` | settings |
| `/.nuno/dock.bin` | new dock firmware, if any |

The dock checks the disc ID and track number in a FLAC before reusing or replacing it. It accepts
tag names in any case and reads `2`, `02` and `2/12` as the same number. If the dock cannot read
the log or check a file, it reports a card error and leaves the album in place for another try.

When moving a retained song, the dock keeps complete tags beyond the declared comment count.
Before it discards spare bytes, it follows the remaining metadata blocks and checks the first
audio frame's header, including its number and checksum. If a bad block length points into
the audio or past it, the original stays in place.

In the log, every song has one of three lines:

| Line | Meaning |
|---|---|
| `track N ... file F` | it is there |
| `previous N ... file F` | the same, for an earlier copy that a new one is about to replace |
| `missing N title T` | it isn't there; in a log that ends with `complete`, because it could not be read |

The dock also reads the original `previous N file F` form, which has no measurements.
Optional `year Y`, `genre G`, `discnumber D TOTAL` and `performer N NAME` lines preserve
the album details and guest credits for songs that don't have files yet.

An unfinished log also records where to resume.

- `forced` records a request for a fresh copy until the attempt finishes. It survives a stop
  before the first song and a stop after the last original has been replaced. For older logs
  the dock infers this request from `replacing` or songs still waiting for replacement.
- While `replacing` is present, the original album's names and folder still apply if no new song
  can be read. The `into F` and `target` lines save the new folder and names in case the disc or
  database gives a different answer next time. If all songs were kept in place, the dock can
  restore the original album even when there is no pending song. A `title N T` line preserves
  the intended title when a song still has its old filename.
- `pending N file F` identifies the one song the dock could have installed since the last log update.
  The dock checks the disc ID and track number before replacing that file. A different copy of the
  same song at another destination blocks the copy until the conflict is resolved.
  Before the first install the dock can choose a free folder and look up the names again.
  If the lookup fails, it uses the saved target names.
- Before renaming `copying.tmp`, the dock appends its measurements in a `ready` record and
  saves its file ID and metadata checksums in an `install` line. A rename preserves the first
  cluster on FAT and the inode in the simulator. Either can be reused by a different file.
  The checksums cover the file size, FLAC stream information and Vorbis comments. They let
  the dock recognize a changed file without reading the audio again. Older logs with only
  the file ID still work.
- `metadata N` keeps these checksums for installed songs until the log is complete. Two
  checksums cover the album gain and peak separately. The last checkpoint before updating
  these tags records their exact new values in `finishing`. A restart can then recognize a
  half-finished update and use the same values for every song. Only the first matching gain and
  peak can change. Duplicate fields are covered by the fixed checksum. A copy that goes on takes
  the checksums afresh. Until every song is there, a change to one we saved doesn't make the
  album somebody else's.
- New and moved files put both album fields in one sector, adding padding before the comments
  if necessary. On a song edited in place, either value may already span two sectors. In this
  case `split N` records the number of bytes in the first sector and the checksum of the rest
  for each value. A cut between sector writes leaves the new beginning and the old end.
- If the tags break the format's rules, `identity N` records the file ID in place of `metadata N`.
  The dock checks this ID on a restart and resumes taking checksums once the tags are readable.
  A replacement that reuses the same ID can't be distinguished by ID alone.
- `install none` follows a `pending` line when there was no file at F yet. If one is there later and the
  log has no real `install` line, it isn't from the dock, so the dock doesn't replace it. If
  the card cannot answer that lookup, the dock stops before starting a new log.
  The dock also adds this line after an `install` line if `copying.tmp` is still there, because the song
  never got its name. Only the temporary file shows that, and the next copy replaces it. If
  the card fills during the append, the dock keeps the temporary file and retries on a fresh line.
- `moved N file F` means song N is safe at its new location. The dock checks that F is a separate
  copy of that song before removing it. The `original` and `original spot` lines keep its measurements
  and damaged ranges in case the new folder is taken over. If a retained song has to move back
  because the original is read-only, the log identifies the temporary destination until its
  removal succeeds. Folder cleanup removes only empty directories.
- `kept N` follows a `track` line when the dock had to keep the earlier copy of an unreadable song.
  The warning lasts through a restart.

FAT can't replace a file in one step. The old file is deleted, the new one gets its final name, and
only then does it lose its temporary one. If the card is unplugged in between, a song or a log has only
its temporary name, or it has two names for the same data. Deleting either name would then free data
that the other still needs. Every copy therefore starts by finishing such a rename, whichever disc is in
the drive:

- If both names have the same file ID, the temporary one is emptied without freeing its data
  (`detach` in `files.h`) and then deleted.
- If `new.tmp` is whole and the log it belongs to is gone, it becomes that log.
- If `copying.tmp` is the file in its log's `install` line, and both the original and the destination
  are gone, it moves to the destination.
- If a file can't be read, nothing is deleted and the dock reports a card error. Holding the button
  gets past a file that never becomes readable. Its space stays in use, in case a song needs it.
  The same precaution lets another disc proceed if the old log can't be opened for editing.

A damaged log doesn't lock its disc out. Lines that are too long or make no sense are skipped. If the
line of a song is lost that way, its file can't be told from somebody else's, so the album stays as it is
and the disc is copied to a folder of its own.

Somebody can also put the same album on the player themselves, from another player say, or just the songs
that the dock couldn't read. A folder is theirs if it has every song of the disc under the album's names and
at least one that can't be from this copy. The dock checks even after the last install, when the
log may still list unreadable songs but have no pending song. The dock then
reports "Already on this nuno" and copies nothing. It goes by the disc ID and song number in the tags and
doesn't compare the audio. That also holds without a log, for each folder the dock would try.

If somebody held the button for a new copy, now or before it was stopped, their songs are left alone and the
disc goes to a folder of its own. Old songs of ours still go when their new copies are safe.
If only some songs were copied over, or only some have the names that the dock would give them,
the copy stops until the conflict is resolved, unless it had saved none yet. A fresh copy that so far has only
kept old songs counts as having saved none: it chooses a new folder and takes them along.

A disc with missing songs gets only those when it is put in again, under the names the album has by then.
Holding the button copies all of it afresh. Each `spot` line records a damaged range in sectors relative to
the start of that track. The total of doubtful sectors includes those lost entirely.

## What the dock tells the player

The player's USB drive accepts one extra SCSI command: `0xC1`, 512 bytes out, laid out as `RipStatus` in
`include/nuno/rip_status.h`. The player shows it in place of "Connected". Other drives never get it: the
dock checks for `nuno` in the drive's INQUIRY answer first.

The dock reports “Finishing” while it flushes and ejects the card. It sends the result over the
same USB connection after eject. The player clears that result when a new host configures the drive.
A disc with missing songs ends as `RIP_STAGE_DONE` with `unread` above zero.

On a transfer timeout, the dock resets the USB host and hub before returning the buffer to the caller.
Both devices then enumerate again. Each time the encoder writes a full buffer, the dock syncs the
temporary file before asking the drive for more audio. The card can then account for every cluster
in the interrupted song. On resuming, the dock deletes the temporary file before checking free space.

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
