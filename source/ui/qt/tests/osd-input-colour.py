#!/usr/bin/env python3
# The input display's colour (user-decided, 2026-12-15): while TAStudio's
# recording mode is on, the input shown is the person's own and is drawn in
# Config > Messages' Previous Frame Input colour; otherwise it is the movie's
# and is drawn in the Movie Input colour. The window runs twice: a script sets
# Previous Frame Input to cyan and Movie Input to magenta, records frames with
# buttons held, pauses, and either leaves recording mode on or turns it off.
# The input shown is the same in both runs (the last frame recorded); only its
# colour may differ. The game's picture is greys, reds and a green, so it has
# neither colour.
#   osd-input-colour.py <chimera> <work folder> <project> <package>
import os
import shutil
import struct
import subprocess
import sys
import zlib

chimera, work, project, package = sys.argv[1:5]
shutil.rmtree(work, ignore_errors=True)
os.makedirs(work)
failures = 0


def check(ok, what, got=None):
    global failures
    print(("PASS  " if ok else "FAIL  ") + what + ("" if ok or got is None else "  (" + str(got) + ")"))
    if not ok:
        failures += 1


def png(path):
    """a PNG's pixels: width, height and its rows of (r, g, b) bytes, 8 bits a channel"""
    with open(path, "rb") as f:
        data = f.read()
    pos, idat = 8, b""
    while pos < len(data):
        n = struct.unpack(">I", data[pos:pos + 4])[0]
        kind, body = data[pos + 4:pos + 8], data[pos + 8:pos + 8 + n]
        pos += 12 + n
        if kind == b"IHDR":
            w, h, depth, colour = struct.unpack(">IIBB", body[:10])
        elif kind == b"IDAT":
            idat += body
    bpp = 3 if colour == 2 else 4
    raw, stride, rows, prev, i = zlib.decompress(idat), w * bpp, [], bytearray(w * bpp), 0
    for _ in range(h):
        kind, line = raw[i], bytearray(raw[i + 1:i + 1 + stride])
        i += 1 + stride
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if kind == 1:
                line[x] = (line[x] + a) & 255
            elif kind == 2:
                line[x] = (line[x] + b) & 255
            elif kind == 3:
                line[x] = (line[x] + ((a + b) >> 1)) & 255
            elif kind == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        prev = line
        rows.append(bytes(line) if bpp == 3 else bytes(line[i] for i in range(stride) if i % 4 != 3))
    return w, h, rows


def count(path, like):
    """how many pixels of a picture are like the colour (like(r, g, b))"""
    _, _, rows = png(path)
    return sum(1 for row in rows for i in range(0, len(row), 3) if like(row[i], row[i + 1], row[i + 2]))


def CYAN(r, g, b): return g > 150 and b > 150 and r < 60 and abs(g - b) < 30
def MAGENTA(r, g, b): return r > 150 and b > 150 and g < 90


SCRIPT = """
chimera.customize.neverAskSave = true
local function say(t) io.stderr:write("input colour: " .. t .. "\\n") end
chimera.messages.lastInputColor = "#FF00FFFF"
chimera.messages.movieInputColor = "#FFFF00FF"
chimera.session.showInput = true
tastudio.setrecording(true)
for _ = 1, 30 do
	joypad.set({["P1 A"] = true, ["P1 B"] = true, ["P1 Select"] = true})
	emu.frameadvance()
end
client.pause()
tastudio.setrecording(os.getenv("RECORDING") == "on")
say(string.format("recording %s, buttons shown %s: [%s]", tostring(tastudio.getrecording()),
	tostring(chimera.session.inputText:find("%S") ~= nil), chimera.session.inputText))
while true do emu.yield() end
"""

env = dict(os.environ, QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", ALSOFT_DRIVERS="null")
for recording in ("on", "off"):
    folder = os.path.join(work, recording)
    os.makedirs(folder)
    shot, lua = os.path.join(folder, "window.png"), os.path.join(folder, "input-colour.lua")
    with open(lua, "w") as f:
        f.write(SCRIPT)
    run_env = dict(env, RECORDING=recording, CHIMERA_QT_CONFIG=os.path.join(folder, "settings.json"),
                   CHIMERA_QT_CACHE=os.path.join(folder, "cache"), CHIMERA_QT_RECOVERY=os.path.join(folder, "recovery"),
                   CHIMERA_QT_HASHES=os.path.join(folder, "file-hashes.txt"))
    try:
        done = subprocess.run([chimera, project, package, "--play", "--lua", lua, "--measure", "6", "--screenshot", shot],
                              env=run_env, capture_output=True, text=True, timeout=120)
        out = done.stdout + done.stderr
    except subprocess.TimeoutExpired:
        out = "the window was still running after 120 seconds"
    said = [line for line in out.splitlines() if line.startswith("input colour: ")]
    print("[%s] %s" % (recording, said[-1] if said else "the script said nothing"))
    check(any(("recording %s, buttons shown true" % ("true" if recording == "on" else "false")) in line for line in said),
          "[%s] the frames were recorded and recording mode is %s" % (recording, recording), said)
    if "screenshot: saved" not in out or not os.path.exists(shot):
        check(False, "[%s] the window ran and was shot" % recording, out[-2000:])
        continue
    cyan, magenta = count(shot, CYAN), count(shot, MAGENTA)
    if recording == "on":
        check(cyan > 20 and magenta == 0, "[on] the input shown is drawn in Previous Frame Input's colour (cyan)",
              "%d cyan, %d magenta pixels" % (cyan, magenta))
    else:
        check(magenta > 20 and cyan == 0, "[off] the input shown is drawn in Movie Input's colour (magenta)",
              "%d cyan, %d magenta pixels" % (cyan, magenta))

sys.exit(1 if failures else 0)
