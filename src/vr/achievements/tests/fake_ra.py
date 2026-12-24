# SPDX-FileCopyrightText: 2026 PSXR contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# A made-up RetroAchievements server on 127.0.0.1 for PSXR's tests: the requests rc_client sends to
# dorequest.php (login2, achievementsets, startsession, ping, awardachievement) and badges. Every
# name, password, token and achievement is invented. Desktop only; run with python3 -I.
#
#   fake_ra.py --run PROGRAM [ARGS]    starts it, makes the test discs, runs PROGRAM, checks the log
#   fake_ra.py --serve PORT SETS LOG   until it is stopped (the headset runs): SETS is a JSON file
#       {"<hash>": {"title": .., "console": 12, "achievements": [[id, title, text, points, memaddr]..],
#        "leaderboards": [[id, title, text, memaddr, format]..]}}; "*" stands for any hash
#
# LOG gets a line for each request: what it asked, its User-Agent and its fields, never the
# password or token (only whether they were right).

import hashlib
import http.server
import json
import os
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
import zlib

USER = "FakePlayer"
PASSWORD = os.environ.get("PSXR_FAKE_RA_PASSWORD", "fake-pass-0001")  # the headset run types a shorter one
TOKEN = "raFAKEtoken00000001"
HOST = "retroachievements.org"
MEDIA = "media.retroachievements.org"

lock = threading.Lock()
state = {"down": False, "expired": False, "refuse_award": 0, "unlocked": {}, "hardcore": {}}
log = []
sets = {}
log_file = None


def note(line):
    with lock:
        log.append(line)
        if log_file:
            log_file.write(line + "\n")
            log_file.flush()


def png(rgb, size=64):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    row = b"\0" + bytes(rgb) * size
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(row * size)) + chunk(b"IEND", b""))


def game_for(name):
    one = sets.get(name) or sets.get("*")
    if not one:
        return None
    game_id = one.get("id", 9001)
    out = {"Success": True, "GameId": game_id, "Title": one["title"], "ConsoleId": one["console"],
           "ImageIconUrl": f"https://{MEDIA}/Images/000001.png", "RichPresenceGameId": game_id,
           "RichPresencePatch": "", "Sets": [{
               "AchievementSetId": 1, "GameId": game_id, "Title": None, "Type": "core",
               "ImageIconUrl": f"https://{MEDIA}/Images/000001.png",
               "Achievements": [
                   {"ID": a[0], "Title": a[1], "Description": a[2], "Flags": 3, "Points": a[3], "MemAddr": a[4],
                    "Author": "nobody", "BadgeName": f"{i + 1:05}", "Created": 1, "Modified": 1, "Type": None,
                    "Rarity": 50.0, "RarityHardcore": 10.0, "BadgeURL": f"https://{MEDIA}/Badge/{i + 1:05}.png",
                    "BadgeLockedURL": f"https://{MEDIA}/Badge/{i + 1:05}_lock.png"}
                   for i, a in enumerate(one["achievements"])],
               "Leaderboards": [
                   {"ID": b[0], "Title": b[1], "Description": b[2], "Mem": b[3], "Format": b[4],
                    "LowerIsBetter": 0, "Hidden": False} for b in one.get("leaderboards", [])]}]}
    return out


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def answer(self, code, body, kind="application/json"):
        data = body if isinstance(body, bytes) else json.dumps(body).encode()
        self.send_response(code)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        url = urllib.parse.urlsplit(self.path)
        if url.path == "/test/set":
            for k, v in urllib.parse.parse_qsl(url.query):
                state[k] = json.loads(v)
            return self.answer(200, {})
        if url.path == "/test/log":
            with lock:
                return self.answer(200, "\n".join(log).encode(), "text/plain")
        note(f"GET {url.path} UA={self.headers.get('User-Agent')}")
        if state["down"]:
            return self.answer(503, b"", "text/plain")
        self.answer(200, png((200, 160, 40) if "_lock" not in url.path else (90, 90, 90)), "image/png")

    def do_POST(self):
        text = self.rfile.read(int(self.headers.get("Content-Length", 0))).decode()
        q = dict(urllib.parse.parse_qsl(text))
        what = q.get("r", "?")
        right = q.get("u", "").lower() == USER.lower() and (q.get("t") == TOKEN or (what == "login2" and q.get("p") == PASSWORD))
        fields = " ".join(f"{k}={v}" for k, v in sorted(q.items()) if k not in ("r", "u", "p", "t"))
        by = "password" if "p" in q else "token"
        note(f"POST {self.path} r={what} {by}={'right' if right else 'WRONG'} {fields} UA={self.headers.get('User-Agent')}")
        if state["down"]:
            return self.answer(503, b"", "text/plain")
        if not right or (state["expired"] and "t" in q):
            code = "expired_token" if state["expired"] else "invalid_credentials"
            return self.answer(401, {"Success": False, "Error": "Invalid user/password combination.", "Code": code, "Status": 401})
        if what == "login2":
            return self.answer(200, {"Success": True, "User": USER, "AvatarUrl": f"https://{MEDIA}/UserPic/{USER}.png",
                                     "Token": TOKEN, "Score": 100, "SoftcoreScore": 50, "Messages": 0,
                                     "Permissions": 1, "AccountType": "Registered"})
        if what == "achievementsets":
            game = game_for(q.get("m", ""))
            if not game:
                return self.answer(404, {"Success": False, "Error": "Unknown game", "Code": "not_found", "Status": 404})
            return self.answer(200, game)
        if what == "startsession":
            now = int(time.time())
            return self.answer(200, {"Success": True, "ServerNow": now,
                                     "Unlocks": [{"ID": int(i), "When": w} for i, w in state["unlocked"].items()],
                                     "HardcoreUnlocks": [{"ID": int(i), "When": w} for i, w in state["hardcore"].items()]})
        if what == "awardachievement":
            if state["refuse_award"]:
                state["refuse_award"] -= 1
                return self.answer(503, b"", "text/plain")
            state["unlocked"][q["a"]] = int(time.time())
            if q.get("h") == "1":
                state["hardcore"][q["a"]] = int(time.time())
            return self.answer(200, {"Success": True, "Score": 105, "SoftcoreScore": 55, "AchievementID": int(q["a"]),
                                     "AchievementsRemaining": 1})
        self.answer(200, {"Success": True})


# ---- Small discs, and their hashes by RetroAchievements' own description of them ----

def volume(files):
    """An ISO9660 image of {"DIR/NAME.EXT": bytes}."""
    dirs = {"": []}
    for path in files:
        parts = path.split("/")
        for i in range(len(parts)):
            parent, name = "/".join(parts[:i]), "/".join(parts[:i + 1])
            if i < len(parts) - 1 and name not in dirs:
                dirs[name] = []
            if name not in dirs[parent]:
                dirs[parent].append(name)
    lba, places = 18, {}
    for d in dirs:
        places[d] = (lba, 2048, True)
        lba += 1
    for path, data in files.items():
        places[path] = (lba, len(data), False)
        lba += max(1, (len(data) + 2047) // 2048)

    def record(name, place):
        at, size, is_dir = place
        n = name.encode() if isinstance(name, str) else name
        if not is_dir:
            n += b";1"
        r = bytearray(33) + n + (b"" if len(n) % 2 else b"\0")
        r[0] = len(r)
        struct.pack_into("<I", r, 2, at)
        struct.pack_into(">I", r, 6, at)
        struct.pack_into("<I", r, 10, size)
        struct.pack_into(">I", r, 14, size)
        r[25] = 2 if is_dir else 0
        r[32] = len(n)
        return bytes(r)
    image = bytearray(lba * 2048)
    pvd = bytearray(2048)
    pvd[0:7] = b"\x01CD001\x01"
    struct.pack_into("<H", pvd, 128, 2048)
    pvd[156:156 + 34] = record(b"\0", places[""])[:34]
    image[16 * 2048:17 * 2048] = pvd
    for d, names in dirs.items():
        body = record(b"\0", places[d]) + record(b"\1", places[""])
        for n in names:
            body += record(n.split("/")[-1], places[n])
        at = places[d][0] * 2048
        image[at:at + len(body)] = body
    for path, data in files.items():
        at = places[path][0] * 2048
        image[at:at + len(data)] = data
    return bytes(image)


def raw(image):
    out = bytearray()
    for i in range(len(image) // 2048):
        out += b"\0" + b"\xff" * 10 + b"\0" + b"\0\0\0\2" + bytes(8) + image[i * 2048:(i + 1) * 2048] + bytes(280)
    return bytes(out)


def cso(image):
    blocks, index, body = len(image) // 2048, [], b""
    at = 24 + 4 * (blocks + 1)
    for i in range(blocks):
        z = zlib.compressobj(9, zlib.DEFLATED, -15)
        packed = z.compress(image[i * 2048:(i + 1) * 2048]) + z.flush()
        index.append(at + len(body))
        body += packed
    index.append(at + len(body))
    return struct.pack("<4sIQIBBH", b"CISO", 24, len(image), 2048, 1, 0, 0) + struct.pack(f"<{blocks + 1}I", *index) + body


def made(seed, size):
    return (hashlib.sha256(seed.encode()).digest() * (size // 32 + 1))[:size]


def make_discs(folder):
    want = {}

    def put(name, data):
        with open(os.path.join(folder, name), "wb") as f:
            f.write(data)
    md5 = lambda *parts: hashlib.md5(b"".join(parts)).hexdigest()
    # PS1: the header's size plus the header, which is less than the file here.
    exe = bytearray(made("ps1", 9000))
    exe[0:8] = b"PS-X EXE"
    struct.pack_into("<I", exe, 28, 4096)
    ps1 = raw(volume({"SYSTEM.CNF": b"BOOT = cdrom:\\SLUS_999.01;1\r\nTCB = 4\r\n", "SLUS_999.01": bytes(exe)}))
    put("one.bin", ps1)
    put("one.cue", b'FILE "one.bin" BINARY\r\n  TRACK 01 MODE2/2352\r\n    INDEX 01 00:00:00\r\n')
    put("one.m3u", b"one.cue\n")
    want["PS1 one.cue"] = want["PS1 one.m3u"] = md5(b"SLUS_999.01", exe[:4096 + 2048])
    # ... in a folder, and with no SYSTEM.CNF
    put("sub.bin", raw(volume({"SYSTEM.CNF": b"BOOT=cdrom:\\EXE\\MAIN.EXE;1\n", "EXE/MAIN.EXE": bytes(exe)})))
    want["PS1 sub.bin"] = md5(b"EXE\\MAIN.EXE", exe[:4096 + 2048])
    put("old.bin", raw(volume({"PSX.EXE": made("plain", 5000)})))
    want["PS1 old.bin"] = md5(b"PSX.EXE", made("plain", 5000))
    elf = b"\x7fELF" + made("ps2", 7000)
    ps2 = volume({"SYSTEM.CNF": b"BOOT2 = cdrom0:\\SLUS_999.02;1\r\nVER = 1.00\r\n", "SLUS_999.02": elf})
    put("two.iso", ps2)
    want["PS2 two.iso"] = md5(b"SLUS_999.02", elf)
    sfo, eboot = made("sfo", 700), made("eboot", 12345)
    psp = volume({"PSP_GAME/PARAM.SFO": sfo, "PSP_GAME/SYSDIR/EBOOT.BIN": eboot})
    put("three.iso", psp)
    put("three.cso", cso(psp))
    want["PSP three.iso"] = want["PSP three.cso"] = md5(sfo, eboot)
    put("four.pbp", b"\0PBP" + made("pbp", 3 << 20))
    want["PSP four.pbp"] = md5(b"\0PBP" + made("pbp", 3 << 20))
    want["PSP one.cue"] = want["PS1 three.iso"] = want["PS1 four.pbp"] = "none"
    with open(os.path.join(folder, "hashes.txt"), "w") as f:
        f.write("".join(f"{k} {v}\n" for k, v in want.items()))
    return want


def serve(port):
    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), Handler)
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server.server_address[1]


def run(args):
    with tempfile.TemporaryDirectory(prefix="psxr-fake-ra-") as folder:
        want = make_discs(folder)
        one = {"title": "Test Game", "console": 12, "achievements": [
            # Byte 0x100 becomes 5, having been something else; the count at 0x104 reaches 3; the
            # scratchpad; an address past the console's memory.
            [101, "First", "Byte 100 is 5.", 5, "0xH000100=5"],
            [102, "Counted", "Byte 104 reaches 3.", 10, "M:0xH000104>=3"],
            [103, "Thrice", "Byte 108 is 1 on 3 frames.", 1, "0xH000108=1.3."],
            [104, "Too Far", "Can't be read.", 25, "0xH300000=1"]],
            "leaderboards": [[201, "Race", "Fast.", "STA:0xH000110=1::CAN:0xH000110=2::SUB:0xH000110=3::VAL:0xH000111", "VALUE"]]}
        sets[want["PS1 one.cue"]] = one
        warned = json.loads(json.dumps(one))
        warned["achievements"].append([101000001, "Warning: Made Up", "The server's own words.", 0, "1=1.3."])
        sets["warned"] = warned
        port = serve(0)
        env = dict(os.environ, PSXR_FAKE_RA_PORT=str(port), PSXR_FAKE_RA_DIR=folder, PSXR_FAKE_RA_USER=USER,
                   PSXR_FAKE_RA_PASSWORD=PASSWORD, PSXR_FAKE_RA_TOKEN=TOKEN, PSXR_FAKE_RA_HOSTS=f"{HOST}={port},{MEDIA}={port}")
        return subprocess.run(args, env=env).returncode


if __name__ == "__main__":
    if len(sys.argv) > 2 and sys.argv[1] == "--run":
        sys.exit(run(sys.argv[2:]))
    if len(sys.argv) == 5 and sys.argv[1] == "--serve":
        with open(sys.argv[3]) as f:
            sets.update(json.load(f))
        log_file = open(sys.argv[4], "a")
        serve(int(sys.argv[2]))
        while True:
            time.sleep(3600)
    print(__doc__ or "fake_ra.py --run PROGRAM | --serve PORT SETS LOG")
    sys.exit(2)
