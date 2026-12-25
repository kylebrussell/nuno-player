#!/usr/bin/env python3
"""Tests of the desktop software. No internet: MusicBrainz is played by files made here.

    NUNO_RIP=<build>/nuno-rip TEST_DISC=<build>/test_disc python3 test_nuno_discs.py
"""
import base64
import hashlib
import io
import json
import os
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
import unittest
import urllib.error
import urllib.request
import zlib
from pathlib import Path
from unittest import mock

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import disc_card      # noqa: E402
import disc_names     # noqa: E402
import nuno_discs     # noqa: E402
from disc_card import Card, CardError, Names  # noqa: E402

RIP, TEST_DISC = os.environ.get("NUNO_RIP"), os.environ.get("TEST_DISC")
JPEG = b"\xff\xd8\xff\xe0" + b"x" * 100
PNG = b"\x89PNG\r\n\x1a\n" + b"y" * 50


def disc_id(starts, first=1):
    """As MusicBrainz makes it, from the starts of the tracks and the end."""
    numbers = [starts[-1] + 150] + [s + 150 for s in starts[:-1]] + [0] * (100 - len(starts))
    text = f"{first:02X}{first + len(starts) - 2:02X}" + "".join(f"{n:08X}" for n in numbers)
    return base64.b64encode(hashlib.sha1(text.encode()).digest()).decode().translate(str.maketrans("+/=", "._-"))


EXAMPLE = [0, 15213, 32164, 46442, 63264, 80339, 95312]


def export(tables: dict) -> io.BytesIO:
    """MusicBrainz's export, with these rows."""
    out = io.BytesIO()
    with tarfile.open(fileobj=out, mode="w:bz2") as tar:
        for name in ["TIMESTAMP"] + sorted(tables):
            rows = "2026-12-16\n" if name == "TIMESTAMP" else "".join("\t".join(str(v) for v in row) + "\n" for row in tables[name])
            info = tarfile.TarInfo(name if name == "TIMESTAMP" else f"mbdump/{name}")
            info.size = len(rows.encode())
            tar.addfile(info, io.BytesIO(rows.encode()))
    out.seek(0)
    return out


def world():
    n = "\\N"
    credit = lambda i, name: (i, name, 1, 1, "x", 0, "gid")
    release = lambda i, name, by, group, status: (i, "gid", name, by, group, status, n, n, n, n, "", 0, -1, "x")
    medium = lambda i, of, place, songs: (i, of, place, 1, "", 0, "x", songs, "gid")
    track = lambda i, on, place, name, by, data="f": (i, "gid", i, on, place, place, name, by, 1000, 0, "x", data)
    toc = lambda i, disc: (i, disc, "00000000", 6, 95462, "{150}", "x")
    return {
        "artist_credit": [credit(1, "Test Artist"), credit(2, "Guest"), credit(3, "Back\\\\slash\\tTab")],
        "cdtoc": [toc(1, disc_id(EXAMPLE)), toc(2, disc_id([0, 500, 1000])), toc(3, disc_id([0, 9000, 12000, 15000])), toc(4, disc_id([0, 77]))],
        "medium": [medium(10, 100, 1, 6), medium(11, 101, 1, 6), medium(12, 102, 2, 2), medium(13, 102, 1, 1), medium(14, 103, 1, 3), medium(15, 104, 1, 6)],
        "medium_cdtoc": [(1, 10, 1, 0, "x"), (2, 11, 1, 0, "x"), (3, 12, 2, 0, "x"), (4, 14, 3, 0, "x"), (5, 15, 1, 0, "x")],
        "release": [release(100, "Test Album (reissue)", 1, 50, 1), release(101, "Test Album", 1, 50, 1), release(102, "Set", 3, 51, n),
                    release(103, "Game", 1, 52, 1), release(104, "Bootleg", 1, 53, 3)],
        "release_country": [(100, 222, 2009, 1, 1), (101, 222, 1998, n, n), (104, 222, 1990, 1, 1)],
        "release_unknown_country": [(102, 2001, n, n)],
        "track": [track(i, m, i % 10, name, 2 if i % 10 == 3 else 1) for m in (10, 11, 15) for i, name in
                  [(m * 10 + k, t) for k, t in enumerate(["One", "Two", "Three", "Four", "Five", "Sixth \u2013 Track"], 1)]] +
                 [track(900, 12, 1, "Hidden", 3), track(901, 12, 2, "x" * 300, 3), track(902, 99, 1, "Not on a CD", 1), track(903, 12, 0, "Pregap", 3)] +
                 [track(910, 14, 1, "[data track]", 1, "t"), track(911, 14, 2, "Theme", 1), track(912, 14, 3, "End", 1)],
        "url": [(1, "unused")],
    }


def flac(path, tags, padding=100, extra=()):
    lines = [t.encode() for t in tags]
    comment = struct.pack("<I", 3) + b"ven" + struct.pack("<I", len(lines)) + b"".join(struct.pack("<I", len(t)) + t for t in lines)
    blocks = [(0, b"S" * 34), (4, comment), *extra] + ([(1, bytes(padding))] if padding is not None else [])
    data = b"fLaC" + b"".join(bytes([k | (128 if i == len(blocks) - 1 else 0)]) + len(d).to_bytes(3, "big") + d for i, (k, d) in enumerate(blocks))
    Path(path).write_bytes(data + b"\xff\xf8AUDIO" * 1000)


class Tested(unittest.TestCase):
    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="nuno-discs-"))
        self.addCleanup(shutil.rmtree, self.root)
        (self.root / ".nuno").mkdir()

    def rip(self, *options, okay=True):
        if not RIP:
            self.skipTest("set NUNO_RIP to the built nuno-rip")
        done = subprocess.run([RIP, "--seconds", "4", *options, "demo", str(self.root)], capture_output=True, text=True)
        self.assertEqual(done.returncode == 0, okay, done.stdout + done.stderr)
        return done.stdout

    def disc(self, i=0):
        return Card(self.root).discs()[i]


class Files(Tested):
    def test_tags(self):
        path = self.root / "a.flac"
        for padding in (100, 4, 0, None):
            flac(path, ["TITLE=Old", "artist=Me", "REPLAYGAIN_TRACK_GAIN=-1.00 dB"], padding, extra=[(3, b"seek" * 18), (6, b"picture")])
            size = path.stat().st_size
            disc_card.write_tags(path, {"TITLE": "Neu \u00fc", "GENRE": "", "DATE": "1999"})
            self.assertEqual(disc_card.read_tags(path), {"TITLE": "Neu \u00fc", "ARTIST": "Me", "REPLAYGAIN_TRACK_GAIN": "-1.00 dB", "DATE": "1999"})
            data = path.read_bytes()
            self.assertTrue(data.endswith(b"\xff\xf8AUDIO" * 1000))
            self.assertEqual(data.count(b"AUDIO"), 1000)
            self.assertIn(b"seek" * 18, data)
            self.assertIn(b"picture", data)
            self.assertEqual(padding == 100, path.stat().st_size == size)  # in place if there is room
            disc_card.write_tags(path, {"DATE": None, "TITLE": "T" * 3000})
            self.assertEqual(disc_card.read_tags(path)["TITLE"], "T" * 3000)
            self.assertNotIn("DATE", disc_card.read_tags(path))
            self.assertTrue(path.read_bytes().endswith(b"\xff\xf8AUDIO" * 1000))
        self.assertEqual([p.name for p in self.root.iterdir() if p.is_file()], ["a.flac"])
        path.write_bytes(b"not music")
        self.assertRaises(CardError, disc_card.write_tags, path, {"TITLE": "x"})
        self.assertEqual(path.read_bytes(), b"not music")

    def test_names_for_files(self):
        self.assertEqual([disc_card.file_part(n, 60) for n in
                          ["AC/DC", "Who?", "A: B", "12:51", '"Heroes"', "Etc...", ".hidden", "Con", "", "a|b<c>*"]],
                         ["AC-DC", "Who", "A - B", "12-51", "'Heroes'", "Etc", "_hidden", "Con_", "_", "a-bc"])
        self.assertEqual(disc_card.file_part("\u00e9" * 50, 61), "\u00e9" * 30)


class Discs(Tested):
    def test_a_period_can_start_a_disc_id(self):
        self.rip("--tracks", "3", "--seconds", "12")
        logs = self.root / disc_card.LOGS
        (logs / "._junk.txt").write_bytes(b"not a rip log")
        discs = Card(self.root).discs()
        self.assertEqual(len(discs), 1)
        self.assertTrue(discs[0].id.startswith("."))
        self.assertTrue(discs[0].complete)

    def test_missing_sectors_are_already_in_the_damage_total(self):
        self.rip("--tracks", "2", "--hole", "2", "75")
        disc = self.disc()
        doubtful, lost = disc.tracks[0][3:5]
        self.assertGreater(lost, 0)
        self.assertEqual(doubtful, lost)
        desk = nuno_discs.Desk(self.root)
        self.assertEqual(desk.state()["discs"][0]["doubtful"], doubtful)
        self.assertEqual([t["doubtful"] for t in desk.open(disc.id)["tracks"]], [doubtful, 0])

    def test_reads_what_the_dock_wrote(self):
        self.rip("--tracks", "5", "--cd-text", "The Paper Lanterns", "Night Drive", "--scratch", "5", "6")
        disc = self.disc()
        self.assertEqual((disc.artist, disc.album, disc.named, disc.complete, len(disc.tracks)), ("The Paper Lanterns", "Night Drive", True, True, 5))
        self.assertGreater(sum(t[2] for t in disc.tracks), 0)
        names = disc.names()
        self.assertEqual(names.titles[1], "Paper Boats")
        self.assertEqual(names.artists, [""] * 5)
        starts = [s for s, _ in disc.starts] + [disc.leadout]
        self.assertEqual(disc.id, disc_id(starts))

    def test_rename(self):
        self.rip("--tracks", "3")
        disc = self.disc()
        self.assertFalse(disc.named)
        old = disc.place(disc.folder)
        audio = [disc.place(t[5]).read_bytes()[-3000:] for t in disc.tracks]
        disc.set_cover(JPEG)
        disc.rename(Names("AC/DC", "Who Made Who: Live", ["One", "", 'The "Third"'], ["", "Guest", "AC/DC"], "1986-05-24", "Rock", 2, 2))
        folder = self.root / "Music/AC-DC/Who Made Who - Live (Disc 2)"
        self.assertEqual(sorted(p.name for p in folder.iterdir()), ["2-01 One.flac", "2-02 Track 2.flac", "2-03 The 'Third'.flac", "cover.jpg"])
        self.assertFalse(old.exists() or old.parent.exists())
        again = self.disc()
        self.assertEqual((again.source, again.artist, again.album), ("user", "AC/DC", "Who Made Who: Live"))
        self.assertEqual([again.place(t[5]).read_bytes()[-3000:] for t in again.tracks], audio)
        tags = disc_card.read_tags(folder / "2-02 Track 2.flac")
        self.assertEqual([tags[k] for k in ("TITLE", "ARTIST", "ALBUMARTIST", "DATE", "GENRE", "DISCNUMBER", "DISCTOTAL", "TRACKNUMBER")],
                         ["Track 2", "Guest", "AC/DC", "1986", "Rock", "2", "2", "2"])
        self.assertIn("REPLAYGAIN_ALBUM_GAIN", tags)
        names = again.names()
        self.assertEqual(names.artists, ["", "Guest", ""])
        again.rename(names)     # the same names: nothing moves
        self.assertEqual(self.disc().folder, "/Music/AC-DC/Who Made Who - Live (Disc 2)")
        self.assertIn("title 1 One", again.lines)
        self.assertIn("Already on this nuno", self.rip("--tracks", "3"))   # and the dock knows it

        names.album, names.discs = "WHO made who: live", 0  # only the case, on a card that ignores it or not
        again.rename(names)
        self.assertEqual(sorted(p.name for p in self.disc().place(self.disc().folder).iterdir())[0], "01 One.flac")

    def test_a_song_that_the_dock_could_not_read(self):
        said = self.rip("--tracks", "3", "--hole", "4", "526", okay=False)      # all of song 2
        self.assertIn("Song 2 can't be read", said)
        disc = self.disc()
        self.assertTrue(disc.complete)
        self.assertEqual(([t[0] for t in disc.tracks], list(disc.missing), disc.songs), ([1, 3], [2], [1, 2, 3]))
        desk = nuno_discs.Desk(self.root)
        self.assertEqual(desk.state()["discs"][0]["missing"], [2])
        rows = desk.open(disc.id)["tracks"]
        self.assertEqual([(r["number"], r["missing"], r["seconds"]) for r in rows], [(1, False, 4), (2, True, 7), (3, False, 10)])
        self.assertEqual(rows[1]["title"], "Track 2")

        # It gets its name with the others, and has it when the dock can read it after all.
        self.assertRaises(CardError, disc.rename, Names("A", "B", ["One", "Three"]))
        names = Names("Me", "Mine", ["First", "Second: Half", "Third"], ["", "Guest Artist", ""], "2006", "Pop", 2, 2)
        disc.rename(names)
        folder = self.root / "Music/Me/Mine (Disc 2)"
        self.assertEqual(sorted(p.name for p in folder.iterdir()), ["2-01 First.flac", "2-03 Third.flac"])
        self.assertEqual(disc_card.read_tags(folder / "2-03 Third.flac")["ARTIST"], "Me")
        again = self.disc()
        self.assertEqual((again.missing, again.names()), ({2: "Second: Half"}, names))
        self.assertEqual(desk.open(disc.id)["tracks"][1]["artist"], "Guest Artist")
        kept = (folder / "2-03 Third.flac").read_bytes()[-3000:]
        self.rip("--tracks", "3", "--hole", "4", "526", okay=False)  # still unreadable: keep the names
        self.assertEqual(self.disc().names(), names)
        self.assertIn("Done", self.rip("--tracks", "3"))
        self.assertEqual(sorted(p.name for p in folder.iterdir()), ["2-01 First.flac", "2-02 Second - Half.flac", "2-03 Third.flac"])
        tags = disc_card.read_tags(folder / "2-02 Second - Half.flac")
        self.assertEqual([tags[k] for k in ("TITLE", "ARTIST", "ALBUM", "ALBUMARTIST", "TRACKNUMBER", "DATE", "GENRE", "DISCNUMBER", "DISCTOTAL")],
                         ["Second: Half", "Guest Artist", "Mine", "Me", "2", "2006", "Pop", "2", "2"])
        self.assertEqual((folder / "2-03 Third.flac").read_bytes()[-3000:], kept)
        self.assertEqual((self.disc().missing, len(self.disc().tracks), self.disc().source), ({}, 3, "user"))

    def test_a_fresh_copy_that_waits_for_a_song(self):
        options = ("--tracks", "3")     # nobody but the person who typed them knows the names
        self.rip(*options)
        self.disc().rename(Names("Me", "Mine", ["First", "Second", "Third"]))
        said = self.rip(*options, "--again", "--hole", "4", "526", okay=False)
        self.assertIn("Song 2 can't be read. Old copy kept.", said)
        self.assertEqual((self.disc().album, len(self.disc().tracks)), ("Mine", 3))
        copy, = Card(self.root).unfinished()
        self.assertEqual((copy.artist, copy.album, copy.disc, copy.songs, copy.of, copy.nearly_done), ("Me", "Mine", self.disc().id, 2, 3, False))
        self.assertGreater(copy.size, 100000)
        self.disc().rename(Names("Me", "Ours", ["First", "2nd", "Third"]))   # the dock goes by that
        self.assertIn("Done", self.rip(*options))
        self.assertEqual(Card(self.root).unfinished(), [])
        self.assertEqual([p.name for p in (self.root / "Music/Me").iterdir()], ["Ours (2)"])
        self.assertEqual(disc_card.read_tags(self.root / "Music/Me/Ours (2)/02 2nd.flac")["TITLE"], "2nd")
        self.assertEqual(self.disc().names().titles, ["First", "2nd", "Third"])

    def waiting(self):
        """One disc that is fine, with a fresh copy that waits for a song."""
        self.rip("--tracks", "3", "--cd-text", "A", "B")
        self.rip("--tracks", "3", "--cd-text", "A", "B", "--again", "--hole", "4", "526", okay=False)
        return next((self.root / disc_card.COPIES).iterdir())

    def test_deleting_an_unfinished_copy(self):
        folder = self.waiting()
        before = {p: p.read_bytes() for p in (self.root / "Music").rglob("*.flac")}
        card = Card(self.root)
        for wrong in ("", "..", "../rips", "nothing"):
            self.assertRaises(CardError, card.delete_unfinished, wrong)
        card.delete_unfinished(folder.name)
        self.assertFalse(folder.exists())
        self.assertEqual({p: p.read_bytes() for p in (self.root / "Music").rglob("*.flac")}, before)
        self.assertIn("Already on this nuno", self.rip("--tracks", "3", "--cd-text", "A", "B"))

    def test_a_read_error_is_not_an_empty_progress_file(self):
        folder = self.waiting()
        progress = folder / "progress.txt"
        progress.write_text(progress.read_text() + "ready -1.00 0.900000 12345678\nto /Music/A/B (2)\n")
        disc = self.disc()
        with mock.patch.object(Path, "read_bytes", side_effect=OSError("card read failed")):
            self.assertRaises(OSError, disc.set_genre, "Pop")
            self.assertRaises(OSError, Card(self.root).delete_unfinished, folder.name)
        self.assertTrue(progress.is_file())
        self.assertEqual(self.disc().genre, "")
        progress.unlink()  # actually absent, as after an interrupted deletion
        Card(self.root).delete_unfinished(folder.name)
        self.assertFalse(folder.exists())

    def test_progress_counts_only_the_latest_record_for_a_song(self):
        progress = self.waiting() / "progress.txt"
        text = progress.read_text()
        card = Card(self.root)
        self.assertEqual(card.unfinished()[0].songs, 2)
        progress.write_text(text + "missing 1 title Harbour Lights\n")
        self.assertEqual(card.unfinished()[0].songs, 1)
        track = next(line for line in text.splitlines() if line.startswith("track 1 "))
        progress.write_text(progress.read_text() + track + "\n")
        self.assertEqual(card.unfinished()[0].songs, 2)

    def test_a_copy_that_the_dock_was_moving(self):
        """Nothing here may change what it has written down until it is done."""
        progress = self.waiting() / "progress.txt"
        text = progress.read_text()
        progress.write_text(text + "ready -1.00 0.900000 12345678\nto /Music/A/B (2)\n")
        disc = self.disc()
        self.assertTrue(Card(self.root).unfinished()[0].nearly_done)
        self.assertRaises(CardError, Card(self.root).delete_unfinished, progress.parent.name)
        self.assertRaises(CardError, disc.rename, Names("C", "D", ["1", "2", "3"]))
        self.assertRaises(CardError, disc.set_genre, "Pop")
        self.assertRaises(CardError, disc.set_cover, JPEG)
        self.assertTrue(progress.exists())
        self.assertEqual(self.disc().names().titles, disc.names().titles)
        progress.write_text(text + "ready -1.00 0.9000")     # that line was never finished
        self.assertFalse(Card(self.root).unfinished()[0].nearly_done)
        ready = "ready -1.00 0.900000 12345678\n"
        for damaged in (text.replace("\nbegin\n", "\n") + ready, text + "\0\0\n" + ready, text + "\0\0\n", ""):
            progress.write_text(damaged)                    # the dock lets that be
            self.disc().set_genre("Pop")
            if ready in damaged:                            # but a part of it may be in the music
                self.assertRaisesRegex(CardError, "may share", Card(self.root).delete_unfinished, progress.parent.name)
        self.assertTrue(progress.exists())
        Card(self.root).delete_unfinished(progress.parent.name)
        self.assertEqual(Card(self.root).unfinished(), [])

    def test_a_genre_added_to_a_named_disc_reaches_the_missing_song(self):
        options = ("--tracks", "3", "--cd-text", "A", "B")
        self.rip(*options, "--hole", "4", "526", okay=False)
        self.disc().set_genre(" Dream Pop ")
        self.assertEqual(self.disc().source, "cd-text")
        self.assertIn("Done", self.rip(*options))
        self.assertEqual(disc_card.read_tags(self.root / "Music/A/B/02 Paper Boats.flac")["GENRE"], "Dream Pop")

    def test_rename_clears_old_credits_and_disc_numbers_from_the_log(self):
        self.rip("--tracks", "3", "--hole", "4", "526", okay=False)
        titles = ["One", "Two", "Three"]
        self.disc().rename(Names("Me", "Mine", titles, ["Band", "Guest", ""], "2001", "Pop", 1, 3))
        self.disc().set_genre("")
        disc = self.disc()
        self.assertFalse(any(line.startswith("genre ") for line in disc.lines))
        self.assertIn("performer 1 Band", disc.lines)
        self.assertIn("performer 2 Guest", disc.lines)
        disc.rename(Names("Me", "Mine", titles))
        self.assertFalse(any(line.startswith(("performer ", "year ", "genre ", "discnumber ")) for line in self.disc().lines))
        self.assertIn("Done", self.rip("--tracks", "3"))
        tags = disc_card.read_tags(self.root / "Music/Me/Mine/02 Two.flac")
        self.assertEqual(tags["ARTIST"], "Me")
        self.assertFalse({"DATE", "GENRE", "DISCNUMBER", "DISCTOTAL"}.intersection(tags))

    def test_rename_leaves_room_for_the_missing_song(self):
        self.rip("--tracks", "3", "--hole", "4", "526", okay=False)
        other = self.root / "Music/Me/Mine/02 Two.flac"
        other.parent.mkdir(parents=True)
        other.write_bytes(b"another disc")
        self.disc().rename(Names("Me", "Mine", ["One", "Two", "Three"]))
        self.assertEqual(self.disc().folder, "/Music/Me/Mine (2)")
        self.assertIn("Done", self.rip("--tracks", "3"))
        self.assertTrue((self.root / "Music/Me/Mine (2)/02 Two.flac").is_file())
        self.assertEqual(other.read_bytes(), b"another disc")

    def test_numbers_and_gains_changed_by_another_program(self):
        self.rip("--tracks", "3", "--cd-text", "A", "B")
        disc = self.disc()
        for i, (number, *_, path) in enumerate(disc.tracks):
            disc_card.write_tags(disc.place(path), {"TRACKNUMBER": [f"{number}/3", f"0{number}", f"0{number}/03"][i],
                                                    "REPLAYGAIN_ALBUM_GAIN": "-5 dB"})
        self.assertIn("Already on this nuno", self.rip("--tracks", "3", "--cd-text", "A", "B"))
        disc.place(disc.tracks[1][5]).unlink()
        self.assertIn("Done", self.rip("--tracks", "3", "--cd-text", "A", "B"))     # just that one
        self.assertEqual([p.name for p in (self.root / "Music/A").iterdir()], ["B"])
        self.assertEqual(len(list((self.root / "Music/A/B").iterdir())), 3)
        self.assertIn("Done", self.rip("--tracks", "3", "--cd-text", "A", "B", "--again"))
        self.assertEqual([p.name for p in (self.root / "Music/A").iterdir()], ["B (2)"])
        self.assertEqual(len(list((self.root / "Music/A/B (2)").iterdir())), 3)

    def test_two_discs_with_one_name(self):
        self.rip("--tracks", "3")
        self.rip("--tracks", "4")
        for album in ("Same", "Different songs"):
            for disc in Card(self.root).discs():
                n = len(disc.tracks)
                title = "Song" if album == "Same" else f"Song on disc with {n} tracks"
                disc.rename(Names("Same", album, [title] * n))
            self.assertEqual(sorted(p.name for p in (self.root / "Music/Same").iterdir()), [album, f"{album} (2)"])
            self.assertEqual(len({d.folder for d in Card(self.root).discs()}), 2)

    def test_a_backup_is_not_an_interrupted_rename(self):
        self.rip("--tracks", "3", "--cd-text", "A", "B")
        disc = self.disc()
        gone = disc.place(disc.tracks[0][5])
        backup = gone.with_name("Backup.flac")
        gone.rename(backup)
        before = backup.read_bytes()
        self.assertRaisesRegex(CardError, "gone", self.disc().rename, Names("A", "C", ["One", "Two", "Three"]))
        self.assertEqual(backup.read_bytes(), before)

    def test_editing_titles_keeps_other_music_in_the_same_folder(self):
        self.rip("--tracks", "2", "--cd-text", "A", "B")
        disc = self.disc()
        disc.set_cover(JPEG)
        other = disc.place(disc.folder) / "02 New.flac"
        other.write_bytes(b"somebody else's music")
        other_cover = disc.place("/Music/A/B (2)/cover.jpg")
        other_cover.parent.mkdir()
        other_cover.write_bytes(b"somebody else's cover")
        disc.rename(Names("A", "B", ["Harbour Lights", "New"]))
        self.assertEqual(other.read_bytes(), b"somebody else's music")
        self.assertEqual(other_cover.read_bytes(), b"somebody else's cover")
        saved = self.disc()
        self.assertEqual(saved.folder, "/Music/A/B (3)")
        self.assertEqual(saved.cover().read_bytes(), JPEG)
        self.assertEqual(saved.names().titles, ["Harbour Lights", "New"])

    def test_no_free_folder_leaves_tags_and_log_untouched(self):
        self.rip("--tracks", "2", "--cd-text", "A", "B")
        disc = self.disc()
        names = Names("A", "B", ["Changed", "New"])
        originals = [disc.log] + [disc.place(t[5]) for t in disc.tracks]
        before = [p.read_bytes() for p in originals]
        for copy in range(1, 100):
            target = disc.place(names.folder(copy)) / "02 New.flac"
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(b"other")
        self.assertRaises(CardError, disc.rename, names)
        self.assertEqual([p.read_bytes() for p in originals], before)
        self.assertEqual(target.read_bytes(), b"other")

    def test_interrupted_renaming_loses_nothing(self):
        real = os.replace
        for stop in range(1, 12):
            shutil.rmtree(self.root / "Music", ignore_errors=True)
            shutil.rmtree(self.root / ".nuno", ignore_errors=True)
            self.rip("--tracks", "3")
            self.disc().set_cover(JPEG)
            count = [0]

            def replace(a, b):
                count[0] += 1
                if count[0] == stop:
                    raise OSError("pulled out")
                real(a, b)
            disc_card.os.replace = replace
            try:
                self.disc().rename(Names("New", "Name", ["a", "b", "c"]))
                finished = True
            except OSError:
                finished = False
            finally:
                disc_card.os.replace = real
            if finished:
                break
            self.assertEqual(len(list((self.root / "Music").rglob("*.flac"))), 3)
            missing = [t for t in self.disc().tracks if not self.disc().place(t[5]).is_file()]
            self.assertEqual(missing, [])           # not even the one that was moving
            self.assertEqual(self.disc().cover().read_bytes(), JPEG)
            self.assertIn("Already on this nuno", self.rip("--tracks", "3"))
            self.disc().rename(Names("New", "Name", ["a", "b", "c"]))
            self.assertEqual((self.root / "Music/New/Name/cover.jpg").read_bytes(), JPEG)
            self.assertFalse(self.disc().moving_cover)
            self.assertEqual(sorted(str(p.relative_to(self.root / "Music")) for p in (self.root / "Music").rglob("*.flac")),
                             ["New/Name/01 a.flac", "New/Name/02 b.flac", "New/Name/03 c.flac"])
            self.assertEqual([t[5] for t in self.disc().tracks], ["/Music/New/Name/01 a.flac", "/Music/New/Name/02 b.flac", "/Music/New/Name/03 c.flac"])
        self.assertTrue(finished)
        self.assertGreater(stop, 5)

    def test_another_cover_left_after_a_cut_stays_there(self):
        self.rip("--tracks", "2", "--cd-text", "A", "B")
        disc = self.disc()
        disc.set_cover(JPEG)
        original = disc.cover()
        real = os.replace

        def replace(a, b):
            if a == original:
                raise OSError("pulled out")
            real(a, b)

        names = Names("New", "Name", ["a", "b"])
        with mock.patch.object(os, "replace", replace):
            self.assertRaises(OSError, disc.rename, names)
        original.write_bytes(b"someone else's picture")
        self.assertIsNone(self.disc().cover())
        self.disc().rename(names)
        self.assertEqual(original.read_bytes(), b"someone else's picture")

    def test_what_is_not_possible(self):
        self.rip("--tracks", "3")
        disc = self.disc()
        self.assertRaises(CardError, disc.rename, Names("A", "B", ["only one"]))
        self.assertRaises(CardError, disc.set_cover, b"GIF89a")
        disc.place(disc.tracks[1][5]).unlink()
        self.assertRaises(CardError, disc.rename, Names("A", "B", ["1", "2", "3"]))
        log = next((self.root / disc_card.LOGS).glob("*.txt"))
        log.write_text(log.read_text().replace("\ncomplete\n", "\n"))
        self.assertRaises(CardError, self.disc().rename, Names("A", "B", ["1", "2", "3"]))
        log.write_text(log.read_text().replace(" file /Music", " file /../../etc"))
        self.assertRaises(CardError, self.disc().place, self.disc().tracks[0][5])
        (self.root / disc_card.LOGS / "rubbish.txt").write_bytes(b"\xff\x00nonsense")
        self.assertEqual(len(Card(self.root).discs()), 1)

    def test_a_log_needs_a_whole_last_line_and_every_song(self):
        self.rip("--tracks", "3")
        log = self.disc().log
        text = log.read_text()
        cases = [text.rstrip("\n")]
        for key in ("track 2 ", "title 1 ", "folder "):
            cases.append("".join(line for line in text.splitlines(True) if not line.startswith(key)))
        for damaged in cases:
            log.write_text(damaged)
            disc = self.disc()
            self.assertFalse(disc.complete)
            self.assertRaisesRegex(CardError, "damaged", disc.rename, disc.names())
            self.assertEqual(log.read_text(), damaged)


class NamesFile(Tested):
    def build(self, tables=None):
        path = self.root / ".nuno" / "names.db"
        count = disc_names.build(export(tables or world()), str(path), time.struct_time((2026, 12, 16, 0, 0, 0, 0, 0, 0)))
        return path, count

    def test_builds(self):
        path, count = self.build()
        self.assertEqual(count, 3)      # and not the disc without songs
        self.assertEqual(disc_names.describe(path), (3, "2026-12-16"))
        self.assertEqual([p.name for p in path.parent.iterdir()], ["names.db"])
        self.assertIn(b"Test Artist\0Test Album\0\0One\0", path.read_bytes())       # the oldest official one
        self.assertIn(b"Back\\slash Tab\0Set\0\0Hidden\0" + b"x" * 127 + b"\0", path.read_bytes())
        self.assertNotIn(b"Pregap", path.read_bytes())
        self.assertNotIn(b"data track", path.read_bytes())

    def test_the_dock_reads_it(self):
        if not TEST_DISC:
            self.skipTest("set TEST_DISC to the built test_disc")
        self.build()
        done = subprocess.run([TEST_DISC], env={**os.environ, "NUNO_DB": str(self.root)}, capture_output=True, text=True)
        self.assertEqual(done.returncode, 0, done.stdout)
        self.assertNotIn("IGNORE", done.stdout)

    def test_the_dock_uses_it(self):
        """The dock and this program make the same file names out of awkward ones."""
        self.rip("--tracks", "4")
        disc = self.disc()
        titles = ['"What?" Is: This', "...And Then", "\u00c9t\u00e9 / Winter " + "\u00e9" * 60, "AUX"]
        tables = world()
        n = "\\N"
        tables["cdtoc"].append((9, disc.id, "0", 4, 1, "{}", "x"))
        tables["medium"].append((90, 900, 2, 1, "", 0, "x", 4, "gid"))
        tables["medium"].append((91, 900, 1, 1, "", 0, "x", 4, "gid"))
        tables["medium_cdtoc"].append((9, 90, 9, 0, "x"))
        tables["artist_credit"].append((90, "M/A/R/R/S: Live.", 1, 1, "x", 0, "gid"))
        tables["release"].append((900, "gid", "Con", 90, 900, 1, n, n, n, n, "", 0, -1, "x"))
        tables["release_country"].append((900, 222, 1987, n, n))
        tables["track"] += [(990 + i, "gid", 1, 90, i, i, t, 90 if i != 2 else 2, 1, 0, "x", "f") for i, t in enumerate(titles, 1)]
        shutil.rmtree(self.root / "Music")
        shutil.rmtree(self.root / ".nuno" / "rips")
        self.build(tables)
        self.rip("--tracks", "4")
        by_dock = self.disc()
        self.assertEqual((by_dock.source, by_dock.album), ("database", "Con"))
        before = sorted(str(p.relative_to(self.root)) for p in (self.root / "Music").rglob("*"))
        tags = [disc_card.read_tags(by_dock.place(t[5])) for t in by_dock.tracks]
        by_dock.rename(Names("M/A/R/R/S: Live.", "Con", titles, ["", "Guest", "", ""], "1987", "", 2, 2))
        self.assertEqual(sorted(str(p.relative_to(self.root)) for p in (self.root / "Music").rglob("*")), before)
        self.assertEqual([disc_card.read_tags(self.disc().place(t[5])) for t in self.disc().tracks], tags)
        self.assertTrue(any("2-04 AUX_.flac" in name for name in before), before)

    def test_a_broken_export(self):
        tables = world()
        del tables["track"]
        self.assertRaises(CardError, self.build, tables)
        data = export(world()).getvalue()
        self.assertRaises(Exception, disc_names.build, io.BytesIO(data[:len(data) // 2]), str(self.root / "x.db"))
        self.assertEqual([p.name for p in self.root.iterdir()], [".nuno"])


class FakeWeb:
    """Stands in for the internet."""

    def __init__(self, pages):
        self.pages, self.asked = pages, []

    def __call__(self, url, headers=None, timeout=30):
        self.asked.append((url, headers))
        for start, answer in self.pages.items():
            if url.startswith(start):
                answer = answer(url, headers) if callable(answer) else answer
                if isinstance(answer, Exception):
                    raise answer
                return answer if hasattr(answer, "read") else io.BytesIO(answer)
        raise urllib.error.HTTPError(url, 404, "not found", {}, None)


def answer_for(disc, exact=True, albums=("Night Drive",), front=True):
    songs = [{"position": i, "title": f"Song {i}", "artist-credit": [{"name": "Trio", "joinphrase": ""}]} for i in range(1, len(disc.songs) + 1)]
    media = [{"position": 1, "tracks": songs, "discs": [{"id": disc.id if exact else "other"}]}]
    return {**({"id": disc.id} if exact else {}), "releases": [
        {"id": f"r{i}", "title": a, "status": "Official", "date": f"200{i}", "country": "GB", "media": media,
         "artist-credit": [{"name": "Trio", "joinphrase": ""}], "cover-art-archive": {"front": front},
         "release-group": {"id": "g", "first-release-date": "1999-01-01", "genres": [{"name": "dream pop", "count": 3}, {"name": "rock", "count": 1}]}}
        for i, a in enumerate(albums)]}


class Page(Tested):
    def setUp(self):
        super().setUp()
        self.desk = nuno_discs.Desk(str(self.root))
        self.server, self.address = nuno_discs.serve(self.desk)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)
        self.real = disc_names.fetch
        self.addCleanup(setattr, disc_names, "fetch", self.real)
        disc_names._last[0] = 0.0

    def ask(self, path, body=None, raw=None, key=None, host=None, okay=True):
        headers = {"X-Key": nuno_discs.Page.key if key is None else key}
        if host:
            headers["Host"] = host
        request = urllib.request.Request(self.address.split("/?")[0] + path, raw or json.dumps(body or {}).encode(), headers)
        try:
            with urllib.request.urlopen(request, timeout=30) as answer:
                self.assertTrue(okay)
                return json.load(answer)
        except urllib.error.HTTPError as error:
            self.assertFalse(okay, error.read())
            return error.code

    def wait(self):
        for _ in range(400):
            job = self.ask("/state")["job"]
            if job["finished"]:
                return job
            time.sleep(0.05)
        self.fail("it never finished")

    def test_a_disc_with_a_missing_song_is_found_too(self):
        self.rip("--tracks", "3", "--hole", "4", "526", okay=False)
        disc = self.disc()
        disc_names.fetch = FakeWeb({f"{disc_names.API}/discid/": json.dumps(answer_for(disc)).encode(), disc_names.COVERS: JPEG})
        self.ask("/fill")
        self.assertEqual(self.wait()["text"], "Completed 1 disc.")
        self.assertEqual(sorted(p.name for p in (self.root / "Music/Trio/Night Drive").iterdir()), ["01 Song 1.flac", "03 Song 3.flac", "cover.jpg"])
        self.assertEqual(self.ask("/state")["discs"][0]["missing"], [2])
        self.assertEqual([t["title"] for t in self.ask("/open", {"id": disc.id})["tracks"]], ["Song 1", "Song 2", "Song 3"])

    def test_only_for_the_page_itself(self):
        with urllib.request.urlopen(self.address) as answer:
            self.assertIn(nuno_discs.Page.key, answer.read().decode())
        self.assertRaises(urllib.error.HTTPError, urllib.request.urlopen, self.address.split("?")[0])
        self.assertEqual(self.ask("/state", key="wrong", okay=False), 403)
        self.assertEqual(self.ask("/state", host="evil.example:80", okay=False), 403)
        self.assertEqual(self.ask("/nonsense", okay=False), 400)
        self.assertEqual(self.ask("/open", {"id": "../../x"}, okay=False), 400)

    def test_no_card(self):
        self.desk.path = str(self.root / "gone")
        self.assertIsNone(self.ask("/state")["card"])
        self.assertEqual(self.ask("/open", {"id": "x"}, okay=False), 400)

    def test_everything_with_one_click(self):
        self.rip("--tracks", "3")
        disc = self.disc()
        disc_names.fetch = FakeWeb({f"{disc_names.API}/discid/": json.dumps(answer_for(disc)).encode(), disc_names.COVERS: JPEG})
        self.ask("/fill")
        self.assertEqual(self.wait()["text"], "Completed 1 disc.")
        shown = self.ask("/state")["discs"][0]
        self.assertEqual((shown["artist"], shown["album"], shown["named"], bool(shown["cover"])), ("Trio", "Night Drive", True, True))
        tags = disc_card.read_tags(self.root / "Music/Trio/Night Drive/02 Song 2.flac")
        self.assertEqual((tags["GENRE"], tags["DATE"]), ("Dream Pop", "1999"))
        with urllib.request.urlopen(f"{self.address.replace('/?', '/cover?')}&id={disc.id}") as answer:
            self.assertEqual(answer.read(), JPEG)

    def test_a_choice(self):
        self.rip("--tracks", "3")
        disc = self.disc()
        for exact, albums in ((True, ("One", "Two")), (False, ("One",))):
            self.desk.found.clear()
            disc_names.fetch = FakeWeb({disc_names.API: json.dumps(answer_for(disc, exact, albums)).encode(), disc_names.COVERS: JPEG})
            self.ask("/fill")
            self.assertEqual(self.wait()["text"], "Completed 0 discs. 1 disc needs you to choose.")
            self.assertFalse(self.disc().named)
        opened = self.ask("/look", {"id": disc.id})
        self.assertEqual([f["album"] for f in opened["found"]], ["One"])
        used = self.ask("/use", {"id": disc.id, "which": 0})
        self.assertEqual((used["album"], used["tracks"][2]["title"], used["year"]), ("One", "Song 3", "1999"))

    def test_unfinished_copies(self):
        self.rip("--tracks", "3", "--cd-text", "A", "B")
        self.assertEqual(self.ask("/state")["unfinished"], [])
        self.rip("--tracks", "3", "--cd-text", "A", "B", "--again", "--hole", "4", "526", okay=False)
        shown, = self.ask("/state")["unfinished"]
        self.assertEqual((shown["artist"], shown["album"], shown["songs"], shown["of"], shown["nearly_done"]), ("A", "B", 2, 3, False))
        self.assertEqual(self.ask("/delete", {"name": "../rips"}, okay=False), 400)
        self.assertEqual(self.ask("/delete", {}, okay=False), 400)
        self.ask("/delete", {"name": shown["name"]})
        self.assertEqual(self.ask("/state")["unfinished"], [])
        self.assertEqual(len(self.ask("/state")["discs"]), 1)

    def test_typed_names_and_a_picture(self):
        self.rip("--tracks", "3")
        disc = self.disc()
        tracks = [{"title": "<b>A</b>"}, {"title": "B", "artist": "Guest"}, {"title": "C"}]
        done = self.ask("/rename", {"id": disc.id, "names": {"artist": "Me", "album": "Mine", "year": "2020", "tracks": tracks, "disc": "1", "discs": "2"}})
        self.assertEqual([t["title"] for t in done["tracks"]], ["<b>A</b>", "B", "C"])
        self.assertEqual((done["disc"], done["discs"], done["tracks"][1]["artist"]), (1, 2, "Guest"))
        self.ask(f"/picture?id={disc.id}", raw=PNG)
        self.assertTrue((self.root / "Music/Me/Mine/cover.png").is_file())
        self.ask(f"/picture?id={disc.id}", raw=JPEG)
        self.assertFalse((self.root / "Music/Me/Mine/cover.png").exists())
        self.assertEqual(self.ask(f"/picture?id={disc.id}", raw=b"rubbish", okay=False), 400)

    def test_without_internet(self):
        self.rip("--tracks", "3")
        disc_names.fetch = FakeWeb({disc_names.API: OSError("no network")})
        real, disc_names.time.sleep = time.sleep, lambda s: None
        try:
            self.assertIn("can't be reached", self.ask("/look", {"id": self.disc().id})["trouble"])
            disc_names.fetch = FakeWeb({})
            opened = self.ask("/look", {"id": self.disc().id})  # it works again, but the disc is unknown
        finally:
            disc_names.time.sleep = real
        self.assertEqual((opened["trouble"], opened["found"]), (None, []))

    def test_the_list_of_names(self):
        kept, nuno_discs.KEPT = nuno_discs.KEPT, self.root / "kept" / "names.db"
        self.addCleanup(setattr, nuno_discs, "KEPT", kept)
        data = export(world()).getvalue()

        class Answer(io.BytesIO):   # a connection that breaks off after a while
            def __init__(self, start):
                super().__init__(data[start:start + 250])
                self.status, self.headers = 206 if start else 200, {"Content-Length": str(len(data))}
        start = lambda headers: int(headers["Range"][6:-1]) if headers else 0
        web = FakeWeb({f"{disc_names.EXPORT}/LATEST": b"20261216-002810\n", f"{disc_names.EXPORT}/20261216-002810/mbdump.tar.bz2": lambda u, h: Answer(start(h))})
        real, disc_names.time.sleep = time.sleep, lambda s: None
        try:
            disc_names.fetch = web
            self.ask("/names")
            job = self.wait()
        finally:
            disc_names.time.sleep = real
        self.assertEqual(job["text"], "The dock now knows 3 discs by name.")
        self.assertGreater(len(web.asked), 3)
        self.assertEqual(self.ask("/state")["names"][0], 3)
        count = len(web.asked)
        (self.root / ".nuno/names.db").unlink()
        self.ask("/names")          # another card: nothing is fetched again
        self.assertFalse(self.wait()["failed"])
        self.assertEqual(len(web.asked), count)
        self.assertTrue((self.root / ".nuno/names.db").is_file())


class Firmware(Tested):
    def test_checks_it(self):
        path = self.root / "dock.bin"
        image = b"\x01" * 256
        path.write_bytes(image + struct.pack("<4sIII", b"NDK1", 256, 7, zlib.crc32(image)))
        self.assertEqual(nuno_discs.check_firmware(path), 7)
        nuno_discs.put_on_card(path, Card(self.root), "dock.bin")
        self.assertEqual((self.root / ".nuno/dock.bin").read_bytes(), path.read_bytes())
        for wrong in (b"", b"x" * 40, path.read_bytes()[:-1], b"\x02" + path.read_bytes()[1:]):
            path.write_bytes(wrong)
            self.assertRaises(CardError, nuno_discs.check_firmware, path)


if __name__ == "__main__":
    unittest.main()
