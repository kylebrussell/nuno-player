# Nuno Disc Ripper

A dock with a CD drive. Stand your nuno in it, put a CD in, and the album is on your nuno. No computer, no buttons, no settings.

![The dock with a player in it](housing/housing.png)

**Nothing here has been built yet.** The board, firmware, software and housing are designed and tested on a computer only. Read [What isn't certain](#what-isnt-certain) before you spend money.

| | |
|---|---|
| [`hardware/`](hardware/README.md) | the two circuit boards, ready to order |
| [`housing/`](housing/README.md) | the printed case, with assembly steps |
| [`core/`](core), [`firmware/`](firmware) | what runs in the dock |
| [`tools/`](tools) | names and covers, on your computer |
| [`sim/`](sim), [`tests/`](tests) | the dock as a program for your computer, and its tests |
| [`DESIGN.md`](DESIGN.md) | sizes, pins and file names that all of them share |

## Using it

1. Plug the dock into a USB-C charger that can give 9 V and 18 W or more.
2. Stand the player in the cradle, USB end down, and put a CD in the tray. Either can come first.
3. When the lights turn green the tray opens. Take the disc out, hold the dock down, and lift the player off.

The album shows up on the player when the whole disc is done. You can put the next disc in straight away. An album should take roughly 10 to 15 minutes, by calculation. While there's no disc, the dock just charges the player, which works as usual.

The player shows how far the copy is:

![Copying, repairing a scratch, and finished](images/player.png)

| Lights | |
|---|---|
| Filling from the left | copying |
| The leading one amber | reading a scratched place again |
| All green | finished |
| The middle one breathing | there's a disc, but no player |
| Two red blinks, repeating | it didn't work, or some songs could not be read; the player says more |
| The first one amber | the charger is too weak |

| Button | |
|---|---|
| Press | open the tray, or stop copying |
| Hold | copy the disc again, even if it's on the player |

Wait for green before lifting the player off. If the player comes loose, put it and the disc back. The dock keeps the songs it has and carries on with the interrupted one. If the CD drive stops answering, the dock restarts it and carries on by itself. If the player reports a save or eject error, leave it docked and hold the button to retry.

## How good are the copies?

The dock writes FLAC, which keeps every bit of the CD. The hard part is getting the bits right, because a CD drive hides its reading errors:

- Every sector is read twice, in separate passes, and has to come out the same. The drive's own error flags count too.
- Places that differ or are flagged get read again, up to 20 times, until enough readings agree.
- Each drive model starts reading a little early or late. The dock corrects that for the drives it knows, so the copy is exact to the sample.
- The dock fills small gaps it can't read with silence. The player warns about damage, and the log and desktop software show which songs are affected. The warning stays with a song when you resume a copy.
- A song that can't be read at all is left out, and the dock copies the rest. Clean the disc and put it in again, and the dock tries only the missing songs. They get any names, guest credits and disc numbers you gave them in the desktop software.
- A bad spot can make the drive stop answering. The dock then reads that song one sector at a time, and leaves out the song if it happens five times. If the drive keeps stopping, the dock gives up and the player says "The CD drive stopped". Hold the button to try again.
- If the drive refuses audio commands, the dock stops. Try another drive.

Each song gets its names, its number and its loudness, so Sound Check works. The log of every disc is in `.nuno/rips` on the card, with checksums.

Hold the button to copy the whole disc again. The new album takes the old one's place once all of it is there, with its cover, and may get new names from the disc or the names database. Tags that you changed in another program don't carry over. The new folder can be called "Album (2)", which only shows on a computer. If a song can't be read this time, the old album stays as it is and the new one waits: the player says "Song 3 can't be read. Old copy kept." Clean the disc and put it back, and the dock reads only that song.

You can edit the songs' tags in other programs. The dock still recognises them if the disc ID and song number stay, and `2`, `02` and `2/12` all count as song 2.

If every song of the disc is already in the album's folder, the player says "Already on this nuno" and nothing is copied, whoever put the songs there. So you can fill in a song that the dock couldn't read with a copy from another player. The dock looks only at the disc ID and song number in the tags, not at the sound, and songs without a disc ID don't count. Hold the button to get a fresh copy in a folder of its own.

The dock never overwrites music. If something else has the name of the album's folder, the disc goes to "Album (2)". Each disc of a set gets a folder of its own, and the player shows them as one album.

**Unfinished copies** don't show up in your music, but take up space, up to a few hundred MB each. The desktop software lists them and can delete them. If the card gets too full for a new disc, the dock deletes unfinished copies of other discs by itself.

It doesn't compare your copy with other people's through AccurateRip. That service [needs an agreement first](http://www.accuraterip.com/3rdparty-access.htm). The log has the checksums it uses, in case you get one.

## Names and covers

Most CDs don't contain their own names. Without any help you get "Unknown Disc" with numbered songs. There are two ways to fix that, and you can use both:

- **Afterwards, on your computer.** Connect the player and click one button. It looks up all new discs in [MusicBrainz](https://musicbrainz.org), names the files and adds covers, years and genres. If a disc has several matches, you choose.
- **By itself, on the dock.** Let the same program put MusicBrainz's list of discs on the card, once. From then on the dock names discs as it copies them. Covers still come from your computer.

```bash
python3 dock/tools/nuno_discs.py
```

![Five discs on the page: one needs a name, one has damage, three are fine](images/names.jpg)

It opens a page in your browser and needs Python 3.9 or newer, nothing else. The page is only reachable from your own computer. A lookup sends the disc's track lengths, and nothing about you. You can also type the names yourself or add your own cover.

**The list of discs** is made from MusicBrainz's public export: an 8 GB download that's read as it arrives and not kept. I haven't run it on the real export. Allow an hour or two, a few GB of temporary space, and a few hundred MB on the card. Your computer keeps the finished list, so another card within 30 days needs no download.

## Settings

None are needed. If you want them, put a text file called `dock.ini` in the `.nuno` folder of the card:

```ini
check = once     # read each disc only once: about twice as fast, but errors can slip through
eject = no       # keep the tray shut when a disc is finished
offset = 667     # for a drive the dock doesn't know: its number from accuraterip.com/driveoffsets.htm
speed = 16       # limit the drive's speed, for less noise
```

## Building

To try all of it without any hardware:

```bash
git submodule update --init --depth 1 external/fatfs external/unity
cmake -S dock -B build-dock && cmake --build build-dock && ctest --test-dir build-dock -j 8
mkdir -p /tmp/card && ./build-dock/nuno-rip --scratch 60 40 demo /tmp/card
```

The tests copy the same discs tens of thousands of times and stop them at every step, so they take a minute or two.

`nuno-rip` is the dock's own code with an imaginary drive, which can have scratches. It takes a folder of WAV files as the disc. To watch the player follow along, build the [player's simulator](../README.md#simulator-quick-start) and run both:

```bash
./build/nuno-sim --device nuno-mini --music /tmp/card/Music --dock /tmp/rip.status &
./build-dock/nuno-rip --pace 20 --status /tmp/rip.status --tracks 5 --cd-text "Some Artist" "Some Album" demo /tmp/card
```

The firmware needs the same tools as the [player's](../README.md#firmware).

```bash
git submodule update --init --depth 1 external/stm32u5xx_hal_driver external/cmsis_device_u5 external/cmsis_core external/FreeRTOS external/fatfs external/tinyusb
cmake -S dock -B build-dock-fw -G Ninja -DBUILD_SIM=OFF
cmake --build build-dock-fw
```

With TinyUSB checked out, the simulator tests also check the dock's USB host FIFO layout. To test the actual firmware image, run `DOCK_BIN="$PWD/build-dock-fw/dock.bin" ctest --test-dir build-dock --output-on-failure`.

Flash `nuno-dock.elf` through J6 the first time. For later updates, run `python3 dock/tools/nuno_discs.py firmware build-dock-fw/dock.bin`, then put the player on the dock. The dock checks the file and its starting addresses before erasing the spare half of flash. It keeps the old firmware and switches back after three unsuccessful starts that reach the trial check. A power cut clears the counter. A failure before that check may require reflashing through J6.

## What isn't certain

- **Drive and cable.** I designed around a slim SATA laptop drive with a ready-made USB cable. Some cables may not pass on the commands for reading audio, or the error flags. Try yours on a computer with a CD copying program first. Any USB CD drive can stand in.
- **Speed.** Compressing the music takes more of the processor's time than anything else. By calculation it keeps up easily, but that's not measured.
- **The plug in the cradle.** I couldn't confirm how far it sticks out. See [Measure these first](housing/README.md#measure-these-first).
- **Updates through the player.** Swapping the two halves of the flash is tested only against a model of the chip.
- **USB timing** with a real hub, drive and player.

The dock's USB side, file writing and copying were tested against imaginary drives that go missing, stall, lie about errors and fill up. macOS found no faults in the FAT32 and exFAT cards that the dock's code wrote.
