"""The nuno's card: the discs that the dock has copied to it, and changing their names.

The dock writes a log for every disc (dock/core/ripper.c). File names follow the same
rules as in dock/core/album.c, so that the dock and this program agree about them.
"""
import dataclasses
import os
import re
import struct
import sys
from pathlib import Path

LOGS = ".nuno/rips"
NAME_BYTES = 127        # what the dock and the player keep of a name
PADDING = 8192          # left in a file when it has to be written afresh
TRACK_LINE = re.compile(r"track (\d+) sectors (\d+) .*?reread (\d+) doubtful (\d+) lost (\d+) file (/.*)$")
MISSING_LINE = re.compile(r"missing (\d+) title (.*)$")
COVERS = ("cover.jpg", "folder.jpg", "front.jpg", "album.jpg", "cover.png", "folder.png")  # as in the player


class CardError(Exception):
    """Something the person can do something about."""


# --- Names of files -------------------------------------------------------

def cut(text: str, size: int) -> str:
    """The start of `text`: at most `size` bytes of UTF-8, and only whole characters."""
    return text.encode("utf-8", "ignore")[:size].decode("utf-8", "ignore")


def tidy(text: str) -> str:
    """A name without control characters, as long as the dock would keep it."""
    return cut("".join(c for c in text if c >= " " and c != "\x7f").strip(), NAME_BYTES).rstrip()


def file_part(name: str, limit: int) -> str:
    """One part of a path, without what FAT and Windows refuse."""
    out, size = "", 0
    for i, c in enumerate(name):
        size += len(c.encode())
        if size > limit:
            break
        if c in "/\\|":
            out += "-"
        elif c == ":":
            if name[i + 1:i + 2] == " ":
                out, size = out + (" -" if size < limit else " "), size + 1
            else:
                out += "-"
        elif c == '"':
            out += "'"
        elif c in "?*<>":
            size -= 1
        else:
            out += c
    out = out.rstrip(". ")
    if out.startswith("."):
        out = "_" + out[1:]
    return out + "_" if out.lower() in ("", "con", "prn", "aux", "nul") else out


@dataclasses.dataclass
class Names:
    artist: str
    album: str
    titles: list                    # one for each track with music
    artists: list = None            # the same, "" where it is the album's
    year: str = ""
    genre: str = ""
    disc: int = 0
    discs: int = 0

    def tidied(self) -> "Names":
        artist = tidy(self.artist) or "Unknown Artist"
        artists = [tidy(a) for a in (self.artists or [""] * len(self.titles))]
        year = re.match(r"\d{4}", str(self.year or ""))
        in_set = 0 < self.disc <= self.discs <= 99 and self.discs > 1
        return Names(artist, tidy(self.album) or "Unknown Album", [tidy(t) for t in self.titles],
                     ["" if a == artist else a for a in artists], year.group() if year else "", tidy(self.genre),
                     self.disc if in_set else 0, self.discs if in_set else 0)

    def folder(self, copy: int = 1) -> str:
        return f"/Music/{file_part(self.artist, 60)}/{file_part(self.album, 80)}" + (f" ({copy})" if copy > 1 else "")

    def file(self, number: int, title: str) -> str:
        disc = f"{self.disc}-" if self.disc else ""
        return f"{disc}{number:02d} {file_part(title, 80)}.flac"


# --- FLAC tags ------------------------------------------------------------

def _blocks(file):
    if file.read(4) != b"fLaC":
        raise CardError(f"{Path(file.name).name} is not a FLAC file")
    blocks, last = [], False
    while not last:
        head = file.read(4)
        size = int.from_bytes(head[1:], "big")
        data = file.read(size)
        if len(head) != 4 or len(data) != size:
            raise CardError(f"{Path(file.name).name} is damaged")
        last = bool(head[0] & 0x80)
        blocks.append((head[0] & 0x7F, data))
    return blocks


def _comments(data: bytes):
    at, vendor = 4 + struct.unpack_from("<I", data)[0], data
    vendor = data[4:at]
    count = struct.unpack_from("<I", data, at)[0]
    at, lines = at + 4, []
    for _ in range(count):
        size = struct.unpack_from("<I", data, at)[0]
        lines.append(data[at + 4:at + 4 + size].decode("utf-8", "replace"))
        at += 4 + size
    return vendor, lines


def read_tags(path) -> dict:
    with open(path, "rb") as file:
        for kind, data in _blocks(file):
            if kind == 4:
                return {k.upper(): v for k, _, v in (line.partition("=") for line in _comments(data)[1])}
    return {}


def write_tags(path, changes: dict):
    """Changes the given tags and keeps the others. None or "" takes one out."""
    with open(path, "r+b") as file:
        blocks = _blocks(file)
        audio = file.tell()
        vendor, lines = next((_comments(d) for k, d in blocks if k == 4), (b"nuno", []))
        left = {k.upper(): v for k, v in changes.items()}
        kept = []
        for line in lines:
            key = line.partition("=")[0].upper()
            if key not in changes:
                kept.append(line)
            elif left.get(key):
                kept.append(f"{key}={left.pop(key)}")
        kept += [f"{k}={v}" for k, v in left.items() if v]
        coded = [line.encode() for line in kept]
        comment = struct.pack("<I", len(vendor)) + vendor + struct.pack("<I", len(coded)) + b"".join(
            struct.pack("<I", len(line)) + line for line in coded)
        blocks = [b for b in blocks if b[0] not in (1, 4)]
        blocks.insert(1, (4, comment))
        size = 4 + sum(4 + len(d) for _, d in blocks) + 4
        in_place = size <= audio
        blocks.append((1, bytes(audio - size if in_place else PADDING)))
        head = b"fLaC" + b"".join(bytes([k | (0x80 if i == len(blocks) - 1 else 0)]) + len(d).to_bytes(3, "big") + d
                                  for i, (k, d) in enumerate(blocks))
        if in_place:
            file.seek(0)
            file.write(head)
            file.flush()
            os.fsync(file.fileno())
            return
        fresh = f"{path}.tmp"
        file.seek(audio)
        with open(fresh, "wb") as out:
            out.write(head)
            while True:
                piece = file.read(1 << 20)
                if not piece:
                    break
                out.write(piece)
            out.flush()
            os.fsync(out.fileno())
    os.replace(fresh, path)


# --- Discs ----------------------------------------------------------------

class Disc:
    """One disc, as its log on the card tells it."""

    def __init__(self, root: Path, log: Path):
        self.root, self.log = root, log
        self.lines = log.read_text("utf-8", "replace").splitlines()
        if not self.lines or not self.lines[0].startswith("nuno-rip 1"):
            raise CardError(f"{log.name} is not a disc's log")
        value = {}
        self.tracks = []        # number, sectors, reread, doubtful, lost, path
        self.missing = {}       # number -> title: the dock could not read these
        self.performers = {}    # number -> artist, where different from the album's
        self.spots = []
        for line in self.lines:
            track = TRACK_LINE.match(line)
            key, _, rest = line.partition(" ")
            if track:
                self.tracks.append([int(v) for v in track.groups()[:5]] + [track.group(6)])
            elif missing := MISSING_LINE.match(line):
                self.missing[int(missing.group(1))] = missing.group(2)
            elif key == "performer":
                number, _, artist = rest.partition(" ")
                if number.isdecimal() and artist:
                    self.performers[int(number)] = artist
            elif key == "spot":
                self.spots.append([int(v) for v in rest.split()])
            else:
                value[key] = rest
        self.id = value.get("disc", log.stem)
        self.artist, self.album = value.get("artist", ""), value.get("album", "")
        self.source, self.folder = value.get("names", "none"), value.get("folder", "")
        self.year, self.genre = value.get("year", ""), value.get("genre", "")
        self.disc, self.discs = map(int, value.get("discnumber", "0 0").split())
        self.complete = "complete" in value
        self.first = int(value.get("first", "1"))
        starts = value.get("toc", "0").split()
        self.starts, self.leadout = [(int(s.rstrip("d")), s.endswith("d")) for s in starts[:-1]], int(starts[-1])
        self.drive, self.offset, self.check = value.get("drive", ""), value.get("offset", ""), value.get("check", "")

    @property
    def songs(self) -> list:
        """The numbers of all songs on the disc, copied or not. Names come in this order."""
        return sorted([t[0] for t in self.tracks] + list(self.missing))

    def seconds(self, number: int) -> int:
        i, ends = number - self.first, self.starts[1:] + [(self.leadout, False)]
        gap = 11400 if ends[i][1] else 0    # before a data session, as in dock/core/toc.c
        return max(0, ends[i][0] - gap - self.starts[i][0]) // 75

    @property
    def named(self) -> bool:
        return self.source != "none"

    def place(self, path: str) -> Path:
        whole = self.root / path.lstrip("/")
        if ".." in Path(path).parts:
            raise CardError(f"{self.log.name} has a wrong path in it")
        return whole

    def musicbrainz_toc(self) -> str:
        """The contents as MusicBrainz counts them: without a data session at the end."""
        starts, end = list(self.starts), self.leadout
        while len(starts) > 1 and starts[-1][1]:
            end = starts.pop()[0] - 11400
        return "+".join(str(n) for n in [self.first, self.first + len(starts) - 1, end + 150] + [s + 150 for s, _ in starts])

    def cover(self):
        folder = self.place(self.folder) if self.folder else None
        return next((folder / n for n in COVERS if (folder / n).is_file()), None) if folder else None

    def names(self) -> Names:
        """Read the tags, using the log for songs that have no file yet."""
        found = {t[0]: read_tags(self.place(t[5])) for t in self.tracks if self.place(t[5]).is_file()}
        first = next(iter(found.values()), {"DATE": self.year, "GENRE": self.genre,
                                            "DISCNUMBER": str(self.disc), "DISCTOTAL": str(self.discs)})
        tags = [found.get(n, {"TITLE": self.missing.get(n, ""), "ARTIST": self.performers.get(n, "")}) for n in self.songs]
        number = lambda key: int(first.get(key, "0")) if first.get(key, "0").isdigit() else 0
        return Names(self.artist, self.album, [t.get("TITLE", "") for t in tags],
                     ["" if t.get("ARTIST", "") == self.artist else t.get("ARTIST", "") for t in tags],
                     first.get("DATE", ""), first.get("GENRE", ""), number("DISCNUMBER"), number("DISCTOTAL"))

    def _write_log(self, artist, album, folder, source):
        values = {"names": source, "artist": artist, "album": album, "folder": folder}
        paths = {t[0]: t[5] for t in self.tracks}
        lines = []
        for line in self.lines:
            track, missing = TRACK_LINE.match(line), MISSING_LINE.match(line)
            key = line.partition(" ")[0]
            if key in ("year", "genre", "discnumber", "performer"):
                continue  # replaced together below, including any that were cleared
            if missing:
                line = line[:missing.start(2)] + self.missing[int(missing.group(1))]
            elif track:
                line = line[:track.start(6)] + paths[int(track.group(1))]
            elif key in values:
                line = f"{key} {values[key]}"
            lines.append(line)
            if key == "folder":
                if self.year:
                    lines.append(f"year {self.year}")
                if self.genre:
                    lines.append(f"genre {self.genre}")
                if self.disc:
                    lines.append(f"discnumber {self.disc} {self.discs}")
                lines.extend(f"performer {n} {artist}" for n, artist in self.performers.items())
        fresh = self.log.with_name("new.tmp")
        with open(fresh, "w", encoding="utf-8", newline="\n") as out:
            out.write("\n".join(lines) + "\n")
            out.flush()
            os.fsync(out.fileno())
        os.replace(fresh, self.log)
        self.lines = lines

    def rename(self, names: Names, source: str = "user"):
        """Gives the disc's files other names, inside and out. Whatever interrupts it, the
        log always says where each file is."""
        if not self.complete:
            raise CardError("The dock has not finished this disc. Put it in again first.")
        names = names.tidied()
        if len(names.titles) != len(self.songs):
            raise CardError("That is a different number of songs")
        if any(not self.place(t[5]).is_file() for t in self.tracks):
            raise CardError("Some of its songs are gone from the card. Put the disc in again first.")
        title = {n: t or f"Track {n}" for n, t in zip(self.songs, names.titles)}
        artist = dict(zip(self.songs, names.artists))
        old = self.folder
        cover = self.cover()
        for copy in range(1, 100):
            folder = names.folder(copy)
            targets = {n: self.place(f"{folder}/{names.file(n, t)}") for n, t in title.items()}
            # A later retry must be able to put the missing songs in this same folder.
            if any(targets[n].exists() for n in self.missing):
                continue
            if any(_occupied(targets[t[0]], self.place(t[5])) for t in self.tracks):
                continue
            if cover and _occupied(self.place(folder) / cover.name, cover):
                continue
            break
        else:
            raise CardError("All 99 folders with that album name are in use. Choose another name.")
        self.place(folder).mkdir(parents=True, exist_ok=True)
        self.missing = {n: title[n] for n in self.missing}  # for when the dock gets hold of them after all
        self.performers = {n: by for n, by in artist.items() if by}
        self.year, self.genre, self.disc, self.discs = names.year, names.genre, names.disc, names.discs
        for track in self.tracks:
            write_tags(self.place(track[5]), {
                "TITLE": title[track[0]], "ARTIST": artist[track[0]] or names.artist, "ALBUM": names.album,
                "ALBUMARTIST": names.artist, "DATE": names.year, "GENRE": names.genre,
                "DISCNUMBER": str(names.disc or ""), "DISCTOTAL": str(names.discs or "")})
        for track in self.tracks:
            target = targets[track[0]]
            before = self.place(track[5])
            if before != target:
                os.replace(before, target)
                track[5] = f"{folder}/{target.name}"
                self._write_log(names.artist, names.album, folder, source)
        self._write_log(names.artist, names.album, folder, source)
        if cover and cover.parent != self.place(folder):
            os.replace(cover, self.place(folder) / cover.name)
        self.artist, self.album, self.folder, self.source = names.artist, names.album, folder, source
        if old and self.place(old) != self.place(folder):
            for left in (self.place(old), self.place(old).parent):
                _remove_if_empty(left)

    def set_genre(self, genre: str):
        """Only that: for a disc whose names are good."""
        genre = tidy(genre)
        for track in self.tracks:
            if self.place(track[5]).is_file():
                write_tags(self.place(track[5]), {"GENRE": genre})
        self.genre = genre
        self._write_log(self.artist, self.album, self.folder, self.source)

    def set_cover(self, picture: bytes):
        kind = "jpg" if picture[:3] == b"\xff\xd8\xff" else "png" if picture[:8] == b"\x89PNG\r\n\x1a\n" else None
        if not kind:
            raise CardError("The picture has to be a JPEG or PNG file")
        folder = self.place(self.folder)
        old = self.cover()
        fresh = folder / "cover.tmp"
        fresh.write_bytes(picture)
        os.replace(fresh, folder / f"cover.{kind}")
        if old and old != folder / f"cover.{kind}":
            old.unlink()


def _occupied(target: Path, source: Path) -> bool:
    """A case-only edit on a FAT card can point back to the original file."""
    return target.exists() and not target.samefile(source)


def _remove_if_empty(folder: Path):
    """Also when only the invisible files are left that computers put everywhere."""
    if folder.is_dir() and folder.name.lower() != "music" and all(
            p.is_file() and (p.name.startswith("._") or p.name in (".DS_Store", "Thumbs.db")) for p in folder.iterdir()):
        for p in folder.iterdir():
            p.unlink()
        folder.rmdir()


class Card:
    def __init__(self, root):
        self.root = Path(root)

    def discs(self) -> list:
        found = []
        for log in sorted((self.root / LOGS).glob("*.txt")):
            if not log.is_file():  # a valid MusicBrainz disc ID can start with a period
                continue
            try:
                found.append(Disc(self.root, log))
            except (CardError, ValueError):
                continue  # not ours, or damaged
        return sorted(found, key=lambda d: (d.named, d.artist.lower(), d.album.lower()))

    def disc(self, disc_id: str) -> Disc:
        for disc in self.discs():
            if disc.id == disc_id:
                return disc
        raise CardError("That disc is not on the card any more")

    @staticmethod
    def find():
        """The card of a nuno that is connected, or in a card reader. None if there is none."""
        if sys.platform == "darwin":
            places = Path("/Volumes").iterdir()
        elif os.name == "nt":
            places = (Path(f"{letter}:/") for letter in "DEFGHIJKLMNOPQRSTUVWXYZ")
        else:
            places = [p for base in ("/media", "/run/media") if Path(base).is_dir() for p in Path(base).glob("*/*")]
        for place in places:
            try:
                if (place / ".nuno").is_dir() and not place.is_symlink():
                    return Card(place)
            except OSError:
                continue
        return None
