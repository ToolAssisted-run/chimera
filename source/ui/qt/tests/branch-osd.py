#!/usr/bin/env python3
# A branch's screenshot with what the window draws over the picture (issue
# 766). The window runs twice with branch-osd.lua: the frame counter in cyan
# and a script's magenta text over the picture, a branch made, and its
# picture shown in TAStudio as when the pointer is over the branch; the
# windows are shot when the run ends. With TAStudio Settings' "branch
# screenshots show the OSD" on, TAStudio's window has the cyan and the
# magenta text in that picture; off (as it is at first), the picture is the
# game's alone, which has neither colour. The main window has both texts in
# both runs.
#   branch-osd.py <chimera> <work folder> <project> <package> <script>
import os
import shutil
import struct
import subprocess
import sys
import zlib

chimera, work, project, package, script = sys.argv[1:6]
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
    if depth != 8 or colour not in (2, 6):
        raise ValueError("a PNG of depth %d, colour type %d" % (depth, colour))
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


# the texts' colours, smoothed edges and all; the game's picture is greys,
# reds and a green, and TAStudio's own blue (83, 217, 255, the arrow at the
# current frame) is not this cyan
def CYAN(r, g, b): return g > 150 and b > 150 and r < 60 and abs(g - b) < 30
def MAGENTA(r, g, b): return r > 150 and b > 150 and g < 90


env = dict(os.environ, QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", ALSOFT_DRIVERS="null")
for option in ("on", "off"):
    folder = os.path.join(work, option)
    os.makedirs(folder)
    shot = os.path.join(folder, "window.png")
    run_env = dict(env, BRANCH_OSD=option, CHIMERA_QT_CONFIG=os.path.join(folder, "settings.json"),
                   CHIMERA_QT_CACHE=os.path.join(folder, "cache"), CHIMERA_QT_RECOVERY=os.path.join(folder, "recovery"),
                   CHIMERA_QT_HASHES=os.path.join(folder, "file-hashes.txt"))
    try:
        done = subprocess.run([chimera, project, package, "--play", "--lua", script, "--measure", "8", "--screenshot", shot],
                              env=run_env, capture_output=True, text=True, timeout=120)
        out = done.stdout + done.stderr
    except subprocess.TimeoutExpired:
        out = "the window was still running after 120 seconds"
    said = [line for line in out.splitlines() if line.startswith("branch osd: ")]
    print("[%s] %s" % (option, said[-1] if said else "the script said nothing"))
    check("screenshot: saved" in out, "[%s] the window ran and was shot" % option, out[-2000:])
    check(any("its picture shown: true" in line for line in said), "[%s] the branch was made and its picture shown" % option, said)
    tastudio = os.path.join(folder, "window-tastudioWindow.png")
    if not os.path.exists(shot) or not os.path.exists(tastudio):
        check(False, "[%s] the main window and TAStudio were shot" % option, out[-2000:])
        continue
    main_cyan, main_magenta = count(shot, CYAN), count(shot, MAGENTA)
    check(main_cyan > 20 and main_magenta > 20, "[%s] the main window shows the frame counter and the script's text" % option,
          "%d cyan, %d magenta pixels" % (main_cyan, main_magenta))
    cyan, magenta = count(tastudio, CYAN), count(tastudio, MAGENTA)
    if option == "on":
        check(cyan > 20 and magenta > 20, "[on] the branch's picture in TAStudio has the frame counter and the script's text",
              "%d cyan, %d magenta pixels" % (cyan, magenta))
    else:
        check(cyan == 0 and magenta == 0, "[off] the branch's picture in TAStudio is the game's alone",
              "%d cyan, %d magenta pixels" % (cyan, magenta))

sys.exit(1 if failures else 0)
