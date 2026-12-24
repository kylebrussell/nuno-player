"""Where names come from: MusicBrainz, asked about one disc or taken along whole.

MusicBrainz's core data is in the public domain (CC0). Covers come from the Cover Art
Archive and belong to whoever made them.
"""
import base64
import json
import os
import sqlite3
import struct
import tarfile
import tempfile
import threading
import time
import urllib.error
import urllib.request

from disc_card import CardError, Names, tidy

API = "https://musicbrainz.org/ws/2"
COVERS = "https://coverartarchive.org"
EXPORT = "https://data.metabrainz.org/pub/musicbrainz/data/fullexport"
# MusicBrainz asks programs to say how their maker can be reached. Set NUNO_CONTACT for that.
AGENT = "nuno-discs/1.0" + (f" ( {os.environ['NUNO_CONTACT']} )" if os.environ.get("NUNO_CONTACT") else "")


def fetch(url: str, headers=None, timeout=30):
    return urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": AGENT, **(headers or {})}), timeout=timeout)


# --- One disc -------------------------------------------------------------

_turn, _last = threading.Lock(), [0.0]


def _ask(path: str):
    """At most one question a second, as they want it."""
    with _turn:
        for attempt in range(4):
            time.sleep(max(0.0, _last[0] + 1.1 - time.monotonic()))
            _last[0] = time.monotonic()
            try:
                with fetch(API + path) as answer:
                    return json.load(answer)
            except urllib.error.HTTPError as error:
                if error.code == 404:
                    return {}
                if error.code not in (429, 503) or attempt == 3:
                    raise CardError(f"MusicBrainz answered with error {error.code}")
                time.sleep(2.0 * (attempt + 1))
            except (OSError, ValueError):
                if attempt == 3:
                    raise CardError("MusicBrainz can't be reached")


def _credit(parts) -> str:
    return "".join(p.get("name", "") + p.get("joinphrase", "") for p in parts or [])


def _genre(*places) -> str:
    for genres in places:
        if genres:
            best = max(genres, key=lambda g: g.get("count", 0))["name"]
            return " ".join(w[:1].upper() + w[1:] for w in best.split(" "))
    return ""


def candidates(answer: dict, disc_id: str, tracks: int) -> list:
    """What MusicBrainz's answer says about a disc: the likeliest first, and each only once."""
    exact, found = answer.get("id") == disc_id, {}
    for release in answer.get("releases", []):
        media = release.get("media", [])
        for medium in media:
            songs = [t for t in medium.get("tracks", []) if t.get("position", 1) > 0]
            has_id = any(d.get("id") == disc_id for d in medium.get("discs", []))
            songs = [t for t in songs if t.get("title") != "[data track]"]
            if len(songs) != tracks or (exact and not has_id):
                continue
            group = release.get("release-group", {})
            artist = _credit(release.get("artist-credit"))
            year = (group.get("first-release-date") or release.get("date") or "")[:4]
            names = Names(artist, release.get("title", ""), [t.get("title", "") for t in songs],
                          [_credit(t.get("artist-credit")) for t in songs], year,
                          _genre(group.get("genres"), release.get("genres")), medium.get("position", 0), len(media)).tidied()
            key = (names.artist, names.album, tuple(names.titles), names.disc, names.discs)
            rank = (release.get("status") == "Official", bool(release.get("cover-art-archive", {}).get("front")),
                    names.discs == 0, -int((release.get("date") or "9999")[:4] or 9999))
            entry = found.setdefault(key, {"rank": rank, "exact": exact, "names": names, "covers": [], "group": group.get("id", ""),
                                           "where": release.get("country") or "", "date": release.get("date") or "", "count": 0})
            entry["count"] += 1
            if release.get("cover-art-archive", {}).get("front"):
                entry["covers"].append(release["id"])
            if rank > entry["rank"]:
                entry.update(rank=rank, names=names, where=release.get("country") or "", date=release.get("date") or "")
    return sorted(found.values(), key=lambda e: (e["count"] > 1, e["rank"], e["count"]), reverse=True)


def look_up(disc) -> list:
    answer = _ask(f"/discid/{disc.id}?fmt=json&cdstubs=no&inc=artist-credits+recordings+release-groups+genres&toc={disc.musicbrainz_toc()}")
    return candidates(answer or {}, disc.id, len(disc.tracks))


def cover(candidate: dict):
    """The front cover, 500 pixels wide, or None."""
    places = [f"/release/{r}/front-500" for r in candidate["covers"][:3]]
    if candidate.get("group"):
        places.append(f"/release-group/{candidate['group']}/front-500")
    for place in places:
        try:
            with fetch(COVERS + place) as answer:
                return answer.read(20 << 20)
        except OSError:
            continue
    return None


# --- All discs: the file that lets the dock name them by itself -----------

MAGIC, VERSION, KEY = b"NUNONAME", 1, 10
TABLES = {  # which columns of MusicBrainz's tables are needed
    "artist_credit": (0, 1), "cdtoc": (0, 1), "medium": (0, 1, 2), "medium_cdtoc": (1, 2),
    "release": (0, 2, 3, 4, 5), "release_country": (0, 2), "release_unknown_country": (0, 1),
    "track": (3, 4, 6, 7, 11),
}
ESCAPES = {b"\\n": b" ", b"\\t": b" ", b"\\r": b" ", b"\\b": b"", b"\\f": b"", b"\\v": b"", b"\\\\": b"\\"}


def _text(field: bytes) -> str:
    if b"\\" in field:
        out, at = b"", 0
        while at < len(field):
            pair = field[at:at + 2]
            if pair in ESCAPES:
                out, at = out + ESCAPES[pair], at + 2
            else:
                out, at = out + field[at:at + 1], at + 1
        field = out
    return tidy(field.decode("utf-8", "replace"))


def _number(field: bytes) -> int:
    return 0 if field == b"\\N" else int(field)


def _rows(table: str, lines, wanted):
    """The rows of one table, as sqlite takes them."""
    columns = TABLES[table]
    for line in lines:
        f = line.rstrip(b"\n").split(b"\t")
        if table == "track":
            medium = int(f[3])
            if (wanted is None or medium in wanted) and f[11] == b"f" and f[4] != b"0":
                yield medium, int(f[4]), _text(f[6]), int(f[7])
        elif table == "artist_credit":
            yield int(f[0]), _text(f[1])
        elif table == "cdtoc":
            yield int(f[0]), f[1].decode()
        elif table == "release":
            yield int(f[0]), _text(f[2]), int(f[3]), int(f[4]), _number(f[5])
        else:
            yield tuple(_number(f[c]) for c in columns)


def build(export, out_path: str, day=None, folder=None, say=lambda text: None) -> int:
    """Reads MusicBrainz's export (a file object of mbdump.tar.bz2) once from start to
    end and writes the names file. Returns how many discs it knows."""
    day = day or time.localtime()
    with tempfile.TemporaryDirectory(dir=folder, prefix="nuno-names-") as work:
        db = sqlite3.connect(os.path.join(work, "names.sqlite"))
        db.executescript("""
            PRAGMA journal_mode=OFF; PRAGMA synchronous=OFF; PRAGMA cache_size=-200000;
            CREATE TABLE artist_credit(id INTEGER PRIMARY KEY, name TEXT);
            CREATE TABLE cdtoc(id INTEGER PRIMARY KEY, discid TEXT);
            CREATE TABLE medium(id INTEGER PRIMARY KEY, release INT, position INT);
            CREATE TABLE medium_cdtoc(medium INT, cdtoc INT);
            CREATE TABLE release(id INTEGER PRIMARY KEY, name TEXT, credit INT, grp INT, status INT);
            CREATE TABLE release_country(release INT, year INT);
            CREATE TABLE release_unknown_country(release INT, year INT);
            CREATE TABLE track(medium INT, position INT, name TEXT, credit INT, PRIMARY KEY(medium, position)) WITHOUT ROWID;
        """)
        left, wanted = set(TABLES), None
        with tarfile.open(fileobj=export, mode="r|bz2", bufsize=1 << 18) as tar:
            for member in tar:
                table = member.name.rpartition("/")[2]
                if table not in left:
                    continue
                say(f"Reading {table.replace('_', ' ')}")
                marks = ",".join("?" * {"artist_credit": 2, "cdtoc": 2, "medium": 3, "release": 5, "track": 4}.get(table, 2))
                db.executemany(f"INSERT OR IGNORE INTO {table} VALUES({marks})", _rows(table, tar.extractfile(member), wanted))
                left.discard(table)
                if table == "medium_cdtoc":
                    wanted = {m for m, in db.execute("SELECT medium FROM medium_cdtoc")}
                if not left:
                    break
        if left:
            raise CardError(f"The export is not complete: {', '.join(sorted(left))} is missing")
        say("Putting it together")
        db.executescript("""
            CREATE INDEX by_toc ON medium_cdtoc(cdtoc);
            CREATE INDEX by_release ON medium(release);
            CREATE TABLE year(release INTEGER PRIMARY KEY, year INT);
            INSERT INTO year SELECT release, MIN(year) FROM (SELECT * FROM release_country UNION ALL SELECT * FROM release_unknown_country)
                WHERE year > 0 GROUP BY release;
            CREATE TABLE group_year(grp INTEGER PRIMARY KEY, year INT);
            INSERT INTO group_year SELECT grp, MIN(year) FROM release JOIN year ON year.release = release.id GROUP BY grp;
        """)
        count = _write(db, out_path, day)
        db.close()
    return count


def _write(db, out_path: str, day) -> int:
    """The layout is described in dock/core/names_db.h."""
    index, fresh = [], out_path + ".tmp"
    records = out_path + ".records"
    find = db.execute
    with open(records, "wb") as out:
        for toc, disc_id in db.execute("SELECT id, discid FROM cdtoc"):
            try:
                key = base64.b64decode(disc_id.replace(".", "+").replace("_", "/").replace("-", "="), validate=True)[:KEY]
            except ValueError:
                continue
            best = find("""SELECT m.id, m.position, r.id, r.name, a.name, r.credit, g.year,
                                  (SELECT COUNT(*) FROM medium o WHERE o.release = r.id)
                           FROM medium_cdtoc c JOIN medium m ON m.id = c.medium JOIN release r ON r.id = m.release
                           JOIN artist_credit a ON a.id = r.credit LEFT JOIN year y ON y.release = r.id
                           LEFT JOIN group_year g ON g.grp = r.grp
                           WHERE c.cdtoc = ? ORDER BY r.status = 1 DESC, COALESCE(y.year, 9999), r.id LIMIT 1""", (toc,)).fetchone()
            songs = best and find("""SELECT t.name, t.credit, a.name FROM track t LEFT JOIN artist_credit a ON a.id = t.credit
                                     WHERE t.medium = ? ORDER BY t.position LIMIT 99""", (best[0],)).fetchall()
            if not songs or len(key) != KEY:
                continue
            _, position, _, album, artist, credit, year, media = best
            others = any(c != credit for _, c, _ in songs)
            texts = [artist, album, ""]
            for title, song_credit, song_artist in songs:
                texts.append(title)
                if others:
                    texts.append("" if song_credit == credit else song_artist or "")
            body = b"".join(t.encode() + b"\0" for t in texts)
            in_set = 1 < media <= 99 and 0 < position <= media
            index.append(key + out.tell().to_bytes(6, "little"))
            out.write(struct.pack("<HHBBBB", 8 + len(body), year or 0, position if in_set else 0, media if in_set else 0,
                                  len(songs), others) + body)
    index.sort()
    index = [e for i, e in enumerate(index) if i == 0 or e[:KEY] != index[i - 1][:KEY]]
    start = 32 + 65537 * 4 + 16 * len(index)
    fan, at = [], 0
    for bucket in range(65537):
        while at < len(index) and int.from_bytes(index[at][:2], "big") < bucket:
            at += 1
        fan.append(at)
    with open(fresh, "wb") as out, open(records, "rb") as body:
        out.write(MAGIC + struct.pack("<6I", VERSION, len(index), day.tm_year * 10000 + day.tm_mon * 100 + day.tm_mday, 0, 0, 0))
        out.write(struct.pack("<65537I", *fan))
        for entry in index:
            out.write(entry[:KEY] + (int.from_bytes(entry[KEY:], "little") + start).to_bytes(6, "little"))
        while True:
            piece = body.read(1 << 20)
            if not piece:
                break
            out.write(piece)
    os.unlink(records)
    os.replace(fresh, out_path)
    return len(index)


def describe(path):
    """(discs, "2026-12-16") of a names file, or None."""
    try:
        with open(path, "rb") as file:
            head = file.read(32)
        version, discs, day = struct.unpack_from("<3I", head, 8)
        return (discs, f"{day // 10000}-{day // 100 % 100:02d}-{day % 100:02d}") if head[:8] == MAGIC and version == VERSION else None
    except (OSError, struct.error):
        return None


class Download:
    """MusicBrainz's export as a file that can only be read forwards. It carries on by
    itself after an interruption, and nothing of it is kept."""

    def __init__(self, url=None, tell=lambda done, total: None):
        if url is None:
            with fetch(f"{EXPORT}/LATEST") as answer:
                url = f"{EXPORT}/{answer.read(100).decode().strip()}/mbdump.tar.bz2"
        self.url, self.done, self.total, self.tell, self.stream = url, 0, 0, tell, None

    def _open(self):
        self.stream = fetch(self.url, {"Range": f"bytes={self.done}-"} if self.done else None, timeout=60)
        if self.done and self.stream.status != 206:
            raise CardError("The download was interrupted and can't carry on. Start it again.")
        if not self.done:
            self.total = int(self.stream.headers.get("Content-Length") or 0)

    def read(self, size=-1):
        for attempt in range(8):
            try:
                if self.stream is None:
                    self._open()
                data = self.stream.read(size)
                if data or not self.total or self.done >= self.total:
                    self.done += len(data)
                    self.tell(self.done, self.total)
                    return data
            except OSError:
                pass
            self.stream = None
            time.sleep(min(60, 2 ** attempt))
        raise CardError("The download stopped, and the server can't be reached")
