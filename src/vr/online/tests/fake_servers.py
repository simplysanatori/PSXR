# SPDX-FileCopyrightText: 2026 Boto VR contributors, PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Made-up RomM and SteamGridDB servers and a SOCKS5 proxy on 127.0.0.1, for PSXR's tests (after
# Boto VR's Tools/fake-romm.py and OnlineLibrary/tests). Every token, key and game is invented;
# the games are bytes made here. Run with python3 -I.
#
#   fake_servers.py --run PROGRAM [ARGS]   starts them, runs PROGRAM with PSXR_FAKE_* set, ends
#   fake_servers.py --serve ROMM_PORT GRID_PORT   until it is stopped (the headset and Qt runs)
#
# RomM's tests turn it with GET /test/set?key=value and read GET /test/log.

import hashlib
import http.server
import io
import json
import os
import re
import shutil
import socket
import socketserver
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
import zipfile
import zlib

TOKEN = "rmm_FAKE_token_0001"
GRID_KEY = os.environ.get("PSXR_FAKE_GRID_KEY", "sgdb_FAKE_key_00000001")  # the headset run types a shorter one


def made(seed, size):
    out = bytearray()
    n = 0
    while len(out) < size:
        out += hashlib.sha256(f"{seed}:{n}".encode()).digest()
        n += 1
    return bytes(out[:size])


def zipped(files):
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w", zipfile.ZIP_STORED) as z:
        for name, data in files:
            z.writestr(zipfile.ZipInfo(name), data)
    return out.getvalue()


def packed(files, said=None):
    """A game the player zipped; `said`: the unpacked size its directory gives instead."""
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in files:
            link = name.endswith("@")
            info = zipfile.ZipInfo(name.rstrip("@"))
            info.filename = name.rstrip("@")  # as it is, backslashes too
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = (0o120777 if link else 0o100644) << 16
            with z.open(info, "w") as f:
                for at in range(0, len(data), 1 << 20):
                    f.write(data[at:at + (1 << 20)])
            if said is not None:
                info.file_size = said
    return out.getvalue()


def seven(files, rename=None):
    """A .7z of them, by bsdtar (libarchive's); None without it. `rename`: its -s."""
    if not shutil.which("bsdtar"):
        return None
    with tempfile.TemporaryDirectory(prefix="psxr-fake-7z-") as folder:
        for name, data in files:
            with open(os.path.join(folder, name), "wb") as f:
                f.write(data)
        made_at = os.path.join(folder, "out.7z")
        subprocess.run(["bsdtar", "-c", "-P", "--format", "7zip", "-f", made_at, "-C", folder]
                       + (["-s", rename] if rename else []) + [n for n, _ in files], check=True)
        with open(made_at, "rb") as f:
            return f.read()


def cue(track):
    return f'FILE "{track}" BINARY\r\n  TRACK 01 MODE2/2352\r\n    INDEX 01 00:00:00\r\n'.encode()


ROMS = []
CONTENT = {}


def rom(rom_id, platform, name, fs_name, data, sha1=True, multi=None, size=None):
    CONTENT[rom_id] = data
    ROMS.append({
        "id": rom_id, "platform_id": platform, "name": name, "fs_name": fs_name,
        "fs_size_bytes": size if size is not None else sum(len(d) for _, d in multi) if multi else len(data),
        "sha1_hash": (hashlib.sha1(data).hexdigest() if sha1 is True else sha1) if not multi else None,
        "md5_hash": None, "crc_hash": None, "path_cover_large": None, "url_cover": None,
        "has_multiple_files": bool(multi),
        "files": [{"id": rom_id * 100 + i, "file_name": f[0].split("/")[-1], "file_size_bytes": len(f[1])}
                  for i, f in enumerate(multi or [])]})


def multi(rom_id, platform, name, fs_name, files, extra=()):
    rom(rom_id, platform, name, fs_name, zipped(list(files) + list(extra)), multi=list(files))


PS1, PS2, PSP, NES = 11, 12, 13, 14
rom(1, PS1, "Alpha Test", "Alpha Test (USA).pbp", made("alpha", 300000))
rom(2, PS1, "Broken Once", "Broken Once (USA).pbp", made("broken", 400000))
rom(3, PS1, "Wrong Hash", "Wrong Hash (USA).pbp", made("wrong", 5000), sha1="0" * 40)
rom(4, PS1, "Evil Name", "../../evil.pbp", made("evil", 100))
rom(5, PS1, "An Archive", "An Archive (USA).rar", made("rar", 100))
TWO = [("Two Discs (Disc 1).cue", cue("Two Discs (Disc 1).bin")), ("Two Discs (Disc 1).bin", made("d1", 200000)),
       ("Two Discs (Disc 2).cue", cue("Two Discs (Disc 2).bin")), ("Two Discs (Disc 2).bin", made("d2", 150000))]
# As RomM's own playlist: every file, tracks too.
multi(6, PS1, "Two Discs", "Two Discs", TWO, [("Two Discs.m3u", "\n".join(n for n, _ in TWO).encode())])
multi(7, PS1, "Zip Escape", "Zip Escape", [("../../escape.bin", made("x", 100)), ("Zip Escape.bin", made("y", 100))])
multi(8, PS1, "Cue Escape", "Cue Escape", [("Cue Escape.cue", cue("../../../etc/passwd")), ("Cue Escape.bin", made("z", 100))])
multi(9, PS1, "Zip Bomb", "Zip Bomb", [("Zip Bomb.bin", bytes(40 << 20))])
ROMS[-1]["fs_size_bytes"] = 1000
rom(10, PS1, "Big Game", "Big Game (USA).pbp", made("big", 3000000))
rom(11, PS1, "Control\x07Name", "Control Name (USA).pbp", made("control", 1000), sha1=None)
rom(12, PS1, "Slow Game", "Slow Game (USA).pbp", made("slow", 2000000))
rom(13, PS1, "Web Page", "Web Page (USA).pbp", made("page", 1000))
rom(14, PS1, "Zeta Test", "Zeta Test (USA).pbp", made("zeta", 1000))
# One game in an archive of the player's. The server's hash is the game's in it, not the archive's.
INSIDE = hashlib.sha1(b"the game in it").hexdigest()
CUED = [("Zip Game (USA).cue", cue("Zip Game (USA).bin")), ("Zip Game (USA).bin", made("zip", 200000))]


def archived(rom_id, platform, name, data, kind=".zip", **more):
    if data is not None:
        rom(rom_id, platform, name, f"{name} (USA){kind}", data, sha1=INSIDE, **more)


archived(41, PS1, "Zip Game", packed([("Zip Game (USA)/" + n, d) for n, d in CUED]))
archived(42, PS1, "Junk Zip", made("junk", 5000))
archived(43, PS1, "Climbing Zip", packed([("a.bin", made("a", 100)), ("../../climbed.bin", made("b", 100))]))
archived(44, PS1, "Rooted Zip", packed([("/tmp/psxr-rooted.bin", made("a", 100))]))
archived(45, PS1, "Backslash Zip", packed([("a.bin", made("a", 100)), ("..\\..\\climbed.bin", made("b", 100))]))
archived(46, PS1, "Linked Zip", packed([("Linked Zip.cue", cue("Linked Zip.bin")), ("Linked Zip.bin@", b"/etc/passwd")]))
archived(47, PS1, "Huge Zip", packed([("huge.bin", bytes(1000))], said=6 << 30))
archived(48, PS1, "Lying Zip", packed([("lying.bin", bytes(40 << 20))], said=1000))
archived(49, PS1, "Short Zip", packed(CUED)[:-150])
archived(50, PS1, "Lost Line Zip", packed(CUED))
archived(51, PS1, "Slow Zip", packed([("slow.bin", made("slowzip", 2000000))]))
flipped = bytearray(packed(CUED))
flipped[len(flipped) // 2] ^= 0x55  # in the .bin
archived(52, PS1, "Flipped Zip", bytes(flipped))
archived(53, PS1, "Papers Zip", packed([("readme.txt", b"no game"), ("inner.zip", packed(CUED))]))
archived(54, PS1, "Long Zip", packed([("long.bin", bytes(400 << 20))]))
archived(55, PS1, "Whole Drive Zip", packed(CUED), size=1 << 50)
archived(56, PS1, "Playlist Zip", packed(TWO + [("Mine.m3u", b"# mine\nTwo Discs (Disc 1).cue\nTwo Discs (Disc 2).cue\n")]))
archived(57, PS1, "Late Zip", packed(CUED))
archived(61, PS1, "Seven Game", seven([(n.replace("Zip", "Seven"), d.replace(b"Zip", b"Seven") if n.endswith("cue") else d)
                                       for n, d in CUED]), ".7z")
archived(62, PS1, "Climbing Seven", seven([("a.bin", made("a", 100))], "|^|../../climbed-|"), ".7z")
if CONTENT.get(61):
    archived(63, PS1, "Short Seven", CONTENT[61][:-40], ".7z")
    damaged = bytearray(CONTENT[61])
    damaged[20000] ^= 0x55
    archived(64, PS1, "Flipped Seven", bytes(damaged), ".7z")
archived(22, PS2, "Boxed Two", packed([("Boxed Two (USA).elf", made("boxed2", 700000))]))
archived(32, PSP, "Boxed Three", packed([("Boxed Three (USA).cso", made("boxed3", 300000))]), ".ZIP")
rom(21, PS2, "Second Test", "Second Test (USA).elf", made("second", 700000))
rom(31, PSP, "Third Test", "Third Test (USA).cso", made("third", 500000))
PLATFORMS = [{"id": NES, "slug": "nes", "fs_slug": "nes", "name": "NES", "rom_count": 3},
             {"id": PS1, "slug": "psx", "fs_slug": "psx", "name": "PlayStation", "rom_count": sum(r["platform_id"] == PS1 for r in ROMS)},
             {"id": PS2, "slug": "ps2", "fs_slug": "ps2", "name": "PlayStation 2", "rom_count": 2},
             {"id": PSP, "slug": "psp", "fs_slug": "my-psp", "name": "PSP", "rom_count": 2}]

state = {"answer": "approve", "after": "2", "polls": 0, "cut": {}, "log": [], "token": TOKEN, "slow": "0.02",
         "interval": "1", "expires": "600", "socks": 0}
lock = threading.Lock()


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def reply(self, code, body, kind="application/json", more=()):
        if not isinstance(body, bytes):
            body = json.dumps(body).encode()
        self.send_response(code)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        for name, value in more:
            self.send_header(name, value)
        self.end_headers()
        self.wfile.write(body)

    def body(self):
        return self.rfile.read(int(self.headers.get("Content-Length", "0")))


class RomM(Handler):
    def note(self, text):
        with lock:
            state["log"].append(text)

    def do_GET(self):
        parts = urllib.parse.urlsplit(self.path)
        query = {k: v[0] for k, v in urllib.parse.parse_qs(parts.query).items()}
        path = urllib.parse.unquote(parts.path)
        if path == "/test/set":
            state.update(query)
            state["polls"] = 0
            return self.reply(200, {})
        if path == "/test/log":
            with lock:
                log, state["log"] = state["log"], []
            return self.reply(200, "\n".join(log).encode(), "text/plain")
        self.note(f"GET {parts.path} range={self.headers.get('Range')}")
        if self.headers.get("Authorization") != "Bearer " + state["token"]:
            return self.reply(401, {"detail": "Not authenticated"})
        if path == "/api/platforms":
            return self.reply(200, PLATFORMS)
        if path == "/api/roms":
            wanted = int(query.get("platform_ids", query.get("platform_id", "0")))
            items = [r for r in ROMS if r["platform_id"] == wanted]
            term = query.get("search_term", "").lower()
            items = [r for r in items if term in r["name"].lower()]
            limit, offset = int(query.get("limit", "50")), int(query.get("offset", "0"))
            return self.reply(200, {"items": items[offset:offset + limit], "total": len(items),
                                    "limit": limit, "offset": offset})
        found = re.fullmatch(r"/api/roms/(\d+)/content/.*", path)
        if found and int(found[1]) in CONTENT:
            return self.content(int(found[1]))
        self.reply(404, {"detail": "Not found"})

    def content(self, rom_id):
        data = CONTENT[rom_id]
        if rom_id == 13:
            return self.reply(200, b"<html>Sign in</html>", "text/html")
        start, code = 0, 200
        ranged = re.fullmatch(r"bytes=(\d+)-", self.headers.get("Range") or "")
        if ranged:
            start, code = int(ranged[1]), 206
            if start >= len(data):
                return self.reply(416, {"detail": "Range not satisfiable"})
        part = data[start:]
        self.send_response(code)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(part)))
        if code == 206:
            self.send_header("Content-Range", f"bytes {start}-{len(data) - 1}/{len(data)}")
        self.end_headers()
        # The first time only half of it, then the line is cut.
        if rom_id in (2, 50) and not state["cut"].get(rom_id):
            state["cut"][rom_id] = True
            self.wfile.write(part[:len(part) // 2])
            self.wfile.flush()
            self.connection.shutdown(socket.SHUT_RDWR)
            return
        slow = float(state["slow"]) if rom_id in (12, 51) or state.get("slow_all") else 0
        try:
            for at in range(0, len(part), 32768):
                self.wfile.write(part[at:at + 32768])
                if slow:
                    time.sleep(slow)
        except OSError:
            pass

    def do_POST(self):
        path = urllib.parse.urlsplit(self.path).path
        body = self.body()
        self.note(f"POST {path}")
        if path == "/api/auth/device/init":
            asked = json.loads(body)
            self.note("scopes " + ",".join(sorted(asked.get("requested_scopes", asked.get("scopes", [])))))
            state["polls"] = 0
            return self.reply(201, {"device_code": "dc_fake_0123456789", "user_code": "ABCD-1234",
                                    "verification_path": "/pair/device",
                                    "verification_path_complete": "/pair/device?user_code=ABCD-1234",
                                    "expires_in": int(state["expires"]), "interval": int(state["interval"])})
        if path == "/api/auth/device/token":
            state["polls"] += 1
            if state["polls"] < int(state["after"]) or state["answer"] == "wait":
                return self.reply(400, {"detail": "authorization_pending"})
            if state["answer"] == "deny":
                return self.reply(400, {"detail": "access_denied"})
            if state["answer"] == "expire":
                return self.reply(400, {"detail": "expired_token"})
            return self.reply(200, {"id": 9, "access_token": state["token"], "device_id": "dev-fake",
                                    "scopes": ["me.read", "roms.read", "platforms.read"], "expires_at": None})
        self.reply(404, {"detail": "Not found"})


def png(width, height, rgb, interlace=0):
    raw = b"".join(b"\0" + bytes(rgb) * width for _ in range(height))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, interlace)) +
            chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


class Grid(Handler):
    GAMES = {"alpha test": 501, "second test": 502, "only jpeg": 503}

    def do_GET(self):
        parts = urllib.parse.urlsplit(self.path)
        path = urllib.parse.unquote(parts.path)
        with lock:
            state["log"].append(f"GRID {path} key={'yes' if self.headers.get('Authorization') else 'no'}")
        if path.startswith("/libretro-thumbnails/"):  # raw.githubusercontent.com's place: no such cover
            return self.reply(404, b"404", "text/plain")
        if path.startswith("/grid/"):
            return self.reply(200, png(600, 900, (200, 40, 40) if "alt" in path else (40, 40, 200)), "image/png")
        if self.headers.get("Authorization") != "Bearer " + GRID_KEY:
            return self.reply(401, {"success": False, "errors": ["Unauthorized"]})
        if path.startswith("/api/v2/search/autocomplete/"):
            term = path.rsplit("/", 1)[1].lower()
            return self.reply(200, {"success": True, "data": [
                {"id": i, "name": n.title(), "types": ["steam"], "verified": True}
                for n, i in self.GAMES.items() if term in n]})
        if path.startswith("/api/v2/grids/game/"):
            game = int(path.rsplit("/", 1)[1])
            base = {"width": 600, "height": 900, "nsfw": False, "humor": False}
            kind = "image/jpeg" if game == 503 else "image/png"
            return self.reply(200, {"success": True, "data": [
                dict(base, id=1, url="https://cdn2.steamgriddb.com/grid/blur.png", style="blurred", mime=kind),
                dict(base, id=2, url="https://cdn2.steamgriddb.com/grid/alt.png", style="alternate", mime=kind)]})
        self.reply(404, {"success": False})


class Socks(socketserver.BaseRequestHandler):
    """SOCKS5, no sign-in, CONNECT by name or address; only to this machine."""

    def handle(self):
        s = self.request
        _, count = s.recv(2)
        s.recv(count)
        s.sendall(b"\x05\x00")
        _, _, _, kind = s.recv(4)
        host = s.recv(s.recv(1)[0]) if kind == 3 else socket.inet_ntoa(s.recv(4))
        port = struct.unpack(">H", s.recv(2))[0]
        with lock:
            state["log"].append(f"SOCKS {host}")
        out = socket.create_connection(("127.0.0.1", port))
        s.sendall(b"\x05\x00\x00\x01\x00\x00\x00\x00\x00\x00")

        def pump(a, b):
            try:
                while data := a.recv(65536):
                    b.sendall(data)
                b.shutdown(socket.SHUT_WR)
            except OSError:
                pass

        other = threading.Thread(target=pump, args=(out, s), daemon=True)
        other.start()
        pump(s, out)
        other.join(5)


class Server(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


def start(handler, port=0):
    server = Server(("127.0.0.1", port), handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server.server_address[1]


if __name__ == "__main__":
    if sys.argv[1] == "--serve":
        start(RomM, int(sys.argv[2]))
        start(Grid, int(sys.argv[3]))
        print("ready", flush=True)
        while True:
            time.sleep(3600)
    env = dict(os.environ, PSXR_FAKE_ROMM=str(start(RomM)), PSXR_FAKE_GRID=str(start(Grid)),
               PSXR_FAKE_SOCKS=str(start(Socks)))
    sys.exit(subprocess.run(sys.argv[2:], env=env).returncode)
