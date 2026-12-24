#!/usr/bin/env python3
"""Names and covers for the CDs on your nuno.

    python3 nuno_discs.py                      open the page that does it all
    python3 nuno_discs.py names [export]       put the names of all known discs on the card
    python3 nuno_discs.py firmware <dock.bin>  bring the dock new firmware

It finds the card by itself: connect the nuno to this computer, or put its card in a
card reader. --card <folder> says where it is instead. Needs Python 3.9 and nothing else.
"""
import argparse
import http.server
import json
import os
import secrets
import shutil
import struct
import subprocess
import sys
import threading
import time
import urllib.parse
import webbrowser
import zlib
from pathlib import Path

import disc_names
from disc_card import Card, CardError, Names

HERE = Path(__file__).resolve().parent
KEPT = Path.home() / ".cache" / "nuno-discs" / "names.db"    # to have it for the next card


def put_on_card(source: Path, card: Card, name: str, tell=lambda part: None):
    """Copies a file so that the card has the old one or the new one, never a part."""
    folder = card.root / ".nuno"
    folder.mkdir(exist_ok=True)
    size, done = source.stat().st_size, 0
    if shutil.disk_usage(folder).free < size + (16 << 20):
        raise CardError(f"The card needs {size / 1e6:.0f} MB of free space for this")
    fresh = folder / f"{name}.tmp"
    try:
        with open(source, "rb") as data, open(fresh, "wb") as out:
            while True:
                piece = data.read(4 << 20)
                if not piece:
                    break
                out.write(piece)
                done += len(piece)
                tell(done / size)
            out.flush()
            os.fsync(out.fileno())
        os.replace(fresh, folder / name)
    finally:
        fresh.unlink(missing_ok=True)


def check_firmware(path: Path):
    data = path.read_bytes()
    if len(data) < 16 or len(data) > (2 << 20):
        raise CardError(f"{path.name} is not firmware for the dock")
    magic, size, version, crc = struct.unpack("<4sIII", data[-16:])
    if magic != b"NDK1" or size != len(data) - 16 or crc != zlib.crc32(data[:-16]):
        raise CardError(f"{path.name} is damaged, or not firmware for the dock")
    return version


# --- What the page can ask for --------------------------------------------

class Desk:
    """Everything that the page shows, and the work behind it."""

    def __init__(self, card_path=None):
        self.path, self.lock = card_path, threading.RLock()
        self.found = {}         # disc id -> candidates, or a sentence that says why not
        self.job = None         # what is happening, for all to see
        self.stop = False

    def card(self) -> Card:
        card = Card(self.path) if self.path else Card.find()
        if card is None or not card.root.is_dir():
            raise CardError("No nuno is connected")
        return card

    def state(self) -> dict:
        try:
            card = self.card()
        except CardError:
            return {"card": None, "job": self.job}
        with self.lock:
            return {"card": card.root.name or str(card.root), "job": self.job, "can_eject": self.can_eject(card),
                    "names": disc_names.describe(card.root / ".nuno" / "names.db"),
                    "discs": [self.describe(d) for d in card.discs()],
                    "unfinished": [{"name": c.name, "artist": c.artist, "album": c.album, "songs": c.songs, "of": c.of,
                                    "bytes": c.size, "nearly_done": c.nearly_done and not c.damaged} for c in card.unfinished()]}

    def describe(self, disc) -> dict:
        cover = disc.cover()
        found = self.found.get(disc.id)
        return {
            "id": disc.id, "artist": disc.artist, "album": disc.album, "named": disc.named, "complete": disc.complete,
            "cover": f"{cover.stat().st_mtime_ns:x}" if cover else None, "drive": disc.drive, "check": disc.check,
            "offset": disc.offset, "songs": len(disc.tracks), "seconds": sum(t[1] for t in disc.tracks) // 75,
            "reread": sum(t[2] for t in disc.tracks), "doubtful": sum(t[3] for t in disc.tracks),  # includes lost sectors
            "missing": sorted(disc.missing),
            "looked": found is not None, "trouble": found if isinstance(found, str) else None,
            "found": [self.offer(c) for c in found] if isinstance(found, list) else []}

    @staticmethod
    def offer(candidate) -> dict:
        names = candidate["names"]
        return {"artist": names.artist, "album": names.album, "year": names.year, "genre": names.genre, "disc": names.disc,
                "discs": names.discs, "titles": names.titles, "artists": names.artists, "exact": candidate["exact"],
                "where": candidate["where"], "date": candidate["date"]}

    def open(self, disc_id) -> dict:
        with self.lock:
            disc = self.card().disc(disc_id)
            names, copied = disc.names(), {t[0]: t for t in disc.tracks}
            return {**self.describe(disc), "year": names.year, "genre": names.genre, "disc": names.disc, "discs": names.discs,
                    "tracks": [{"number": n, "title": title, "artist": artist, "seconds": disc.seconds(n), "missing": n not in copied,
                                "reread": copied[n][2] if n in copied else 0, "doubtful": copied[n][3] if n in copied else 0}
                               for n, title, artist in zip(disc.songs, names.titles, names.artists)]}

    def look(self, disc_id, again=False) -> dict:
        disc = self.card().disc(disc_id)
        if again or not isinstance(self.found.get(disc_id), list):
            try:
                self.found[disc_id] = disc_names.look_up(disc)
            except CardError as error:
                self.found[disc_id] = str(error)
        return self.open(disc_id)

    def use(self, disc_id, which=0) -> dict:
        """Takes over what was found: names if the disc has none or if asked to, and the cover."""
        choice = self.found[disc_id][which]
        picture = disc_names.cover(choice)
        with self.lock:
            disc = self.card().disc(disc_id)
            disc.rename(choice["names"])
            if picture:
                disc.set_cover(picture)
        return self.open(disc_id)

    def fill(self, disc_id):
        """The same without a choice to make: whatever is missing and is certain."""
        self.look(disc_id)
        found = self.found.get(disc_id)
        with self.lock:
            disc = self.card().disc(disc_id)
            if not isinstance(found, list) or not found or not disc.complete:
                return False
            if not disc.named and not (found[0]["exact"] and len({(c["names"].artist, c["names"].album) for c in found}) == 1):
                return False    # somebody has to choose
        picture = None if disc.cover() else disc_names.cover(found[0])
        with self.lock:
            disc = self.card().disc(disc_id)
            if not disc.named:
                disc.rename(found[0]["names"])
            elif found[0]["names"].genre and not disc.names().genre:
                disc.set_genre(found[0]["names"].genre)
            if picture:
                disc.set_cover(picture)
        return True

    def fill_all(self, tell):
        wanted = [d for d in self.card().discs() if d.complete and (not d.named or not d.cover())]
        done, left = 0, 0
        for i, disc in enumerate(wanted):
            if self.stop:
                break
            tell(f"Looking up {disc.album or 'a disc'}", i / len(wanted))
            if self.fill(disc.id):
                done += 1
            elif not disc.named:
                left += 1
        word = lambda n: f"{n} disc{'' if n == 1 else 's'}"
        return f"Completed {word(done)}." + (f" {word(left).capitalize()} need{'s' if left == 1 else ''} you to choose." if left else "")

    def rename(self, disc_id, names) -> dict:
        text = lambda key: str(names.get(key) or "")
        number = lambda key: int(text(key)) if text(key).isdigit() else 0
        titles = [str(t.get("title") or "") for t in names.get("tracks", [])]
        artists = [str(t.get("artist") or "") for t in names.get("tracks", [])]
        with self.lock:
            self.card().disc(disc_id).rename(
                Names(text("artist"), text("album"), titles, artists, text("year"), text("genre"), number("disc"), number("discs")))
        return self.open(disc_id)

    def picture(self, disc_id, data) -> dict:
        with self.lock:
            self.card().disc(disc_id).set_cover(data)
        return self.open(disc_id)

    def delete_unfinished(self, name) -> dict:
        with self.lock:
            self.card().delete_unfinished(name)
        return {}

    def get_names(self, tell, export=None):
        """All disc names, onto the card. What was fetched before is used again for a month."""
        KEPT.parent.mkdir(parents=True, exist_ok=True)
        self.card()
        fresh_enough = KEPT.exists() and os.path.getmtime(KEPT) > time.time() - 30 * 86400
        if export or not fresh_enough:
            said = ["Starting", 0.0]

            def progress(done, total):
                said[1] = 0.9 * done / total if total else 0.0
                tell(f"{said[0]} ({done / 1e9:.1f} of {total / 1e9:.1f} GB)", said[1])
                if self.stop:
                    raise CardError("Stopped")

            def say(text):
                said[0] = text
                tell(text, said[1])
            source = open(export, "rb") if export else disc_names.Download(tell=progress)
            disc_names.build(source, str(KEPT), folder=str(KEPT.parent), say=say)
        discs, _ = disc_names.describe(KEPT)
        put_on_card(KEPT, self.card(), "names.db", lambda part: tell("Copying to the card", 0.9 + part / 10))
        return f"The dock now knows {discs:,} discs by name."

    @staticmethod
    def can_eject(card) -> bool:
        return sys.platform == "darwin" and str(card.root).startswith("/Volumes/")

    def eject(self) -> dict:
        with self.lock:
            card = self.card()
            if not self.can_eject(card):
                raise CardError("Eject the card the way you always do")
            done = subprocess.run(["diskutil", "eject", str(card.root)], capture_output=True, text=True, timeout=60)
            if done.returncode:
                raise CardError("Another program is still using the card")
        return {}

    def start(self, work):
        with self.lock:
            if self.job and not self.job["finished"]:
                raise CardError("Something else is still going on")
            self.stop = False
            self.job = {"text": "Starting", "part": 0.0, "finished": False, "failed": False}

        def tell(text, part):
            self.job = {"text": text, "part": round(part, 4), "finished": False, "failed": False}

        def run():
            try:
                text, failed = work(tell), False
            except (CardError, OSError) as error:
                text, failed = str(error), True
            self.job = {"text": text, "part": 1.0, "finished": True, "failed": failed}
        threading.Thread(target=run, daemon=True).start()
        return {}

    def cancel(self):
        self.stop = True
        return {}

    def forget(self):
        if self.job and self.job["finished"]:
            self.job = None
        return {}


# --- The page -------------------------------------------------------------

class Page(http.server.BaseHTTPRequestHandler):
    desk = None
    key = ""
    protocol_version = "HTTP/1.1"

    def log_message(self, *_):
        pass

    def answer(self, code, body: bytes, kind: str):
        self.send_response(code)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Content-Security-Policy", "default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; "
                                                    "img-src 'self' data: blob:; connect-src 'self'; base-uri 'none'; form-action 'none'")
        self.end_headers()
        self.wfile.write(body)

    def ours(self, key) -> bool:
        """Only the page that this program opened, not another website in the same browser."""
        host = (self.headers.get("Host") or "").rpartition(":")[0]
        if host in ("127.0.0.1", "localhost") and secrets.compare_digest(key or "", self.key):
            return True
        self.close_connection = True
        self.answer(403, b"Start nuno_discs.py again and use the page that it opens.", "text/plain")
        return False

    def do_GET(self):
        url = urllib.parse.urlsplit(self.path)
        asked = {k: v[0] for k, v in urllib.parse.parse_qs(url.query).items()}
        if not self.ours(asked.get("key") or self.headers.get("X-Key")):
            return
        try:
            if url.path == "/":
                page = (HERE / "nuno_discs.html").read_text("utf-8").replace("{{KEY}}", self.key)
                self.answer(200, page.encode(), "text/html; charset=utf-8")
            elif url.path == "/cover":
                cover = self.desk.card().disc(asked.get("id", "")).cover()
                if not cover:
                    raise CardError("There is no cover")
                self.answer(200, cover.read_bytes(), "image/png" if cover.suffix == ".png" else "image/jpeg")
            else:
                self.answer(404, b"", "text/plain")
        except (CardError, OSError) as error:
            self.answer(404, str(error).encode(), "text/plain")

    def do_POST(self):
        if not self.ours(self.headers.get("X-Key")):
            return
        size = int(self.headers.get("Content-Length") or 0)
        if size > 20 << 20:
            self.close_connection = True
            self.answer(413, b'{"error": "That picture is too big"}', "application/json")
            return
        body = self.rfile.read(size)
        url = urllib.parse.urlsplit(self.path)
        desk = self.desk
        try:
            if url.path == "/picture":
                result = desk.picture(urllib.parse.parse_qs(url.query)["id"][0], body)
            else:
                asked = json.loads(body or b"{}")
                result = {
                    "/state": lambda: desk.state(),
                    "/open": lambda: desk.open(asked["id"]),
                    "/look": lambda: desk.look(asked["id"], True),
                    "/use": lambda: desk.use(asked["id"], int(asked.get("which", 0))),
                    "/rename": lambda: desk.rename(asked["id"], asked["names"]),
                    "/delete": lambda: desk.delete_unfinished(asked["name"]),
                    "/fill": lambda: desk.start(desk.fill_all),
                    "/names": lambda: desk.start(desk.get_names),
                    "/cancel": desk.cancel, "/forget": desk.forget, "/eject": desk.eject,
                }[url.path]()
            self.answer(200, json.dumps(result).encode(), "application/json")
        except (CardError, OSError) as error:
            self.answer(400, json.dumps({"error": str(error)}).encode(), "application/json")
        except (KeyError, ValueError, IndexError, TypeError, AttributeError):
            self.answer(400, b'{"error": "The page and the program do not fit together. Start both again."}', "application/json")


def serve(desk, port=0):
    Page.desk, Page.key = desk, secrets.token_urlsafe(16)
    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), Page)
    server.daemon_threads = True
    return server, f"http://127.0.0.1:{server.server_address[1]}/?key={Page.key}"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("what", nargs="?", choices=["names", "firmware"])
    parser.add_argument("file", nargs="?")
    parser.add_argument("--card", help="the card's folder")
    parser.add_argument("--port", type=int, default=0, help=argparse.SUPPRESS)
    parser.add_argument("--no-browser", action="store_true", help="only say where the page is")
    asked = parser.parse_args()
    desk = Desk(asked.card)
    try:
        if asked.what == "firmware":
            if not asked.file:
                parser.error("which file?")
            version = check_firmware(Path(asked.file))
            put_on_card(Path(asked.file), desk.card(), "dock.bin")
            print(f"Dock firmware {version} is on the card. Eject it, and put the nuno on the dock.")
        elif asked.what == "names":
            shown = [""]

            def tell(text, part):
                line = f"{part * 100:3.0f}%  {text}"
                if line != shown[0]:
                    shown[0] = line
                    print(f"\r\033[K{line}" if sys.stdout.isatty() else line, end="" if sys.stdout.isatty() else "\n", flush=True)
            if not asked.file and not KEPT.exists():
                print("This downloads MusicBrainz's whole database, 8 GB, and keeps only the names of discs.")
            print("\n" + desk.get_names(tell, asked.file))
        else:
            server, address = serve(desk, asked.port)
            print(f"The page is at {address}\nPress Ctrl-C here when you are done.", flush=True)
            if not asked.no_browser:
                webbrowser.open(address)
            server.serve_forever()
    except CardError as error:
        print(error, file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        print()
    return 0


if __name__ == "__main__":
    sys.exit(main())
