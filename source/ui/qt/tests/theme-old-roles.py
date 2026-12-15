#!/usr/bin/env python3
# A theme file written before the roles that painted nothing were taken out
# (user-decided, 2026-12-15) still loads, and those roles change nothing on
# screen. The window runs three times with one theme, "Probe", in the same
# themes folder: twice with the built-in Dark theme's colours, and once with
# the same colours and every role that was taken out given a loud magenta, as
# an old file would still give them. A script chooses Probe and opens the
# tool and Config windows; the game is paused, so every window is the same
# each time. The two plain runs must give the same pictures (otherwise the
# comparison means nothing), and the old file's run the same pictures again.
# Probe has Dark's colours on purpose: TAStudio's roll sometimes keeps the
# colours of the theme that was on when it was first drawn (Dark, at first),
# and with Dark's colours that cannot change a picture.
#   theme-old-roles.py <chimera> <work folder> <project> <package> <dark.json>
import json
import os
import shutil
import subprocess
import sys

chimera, work, project, package, dark = sys.argv[1:6]
shutil.rmtree(work, ignore_errors=True)
os.makedirs(work)
failures = 0


def check(ok, what, got=None):
    global failures
    print(("PASS  " if ok else "FAIL  ") + what + ("" if ok or got is None else "  (" + str(got) + ")"))
    if not ok:
        failures += 1


# the roles taken out of the themes on 2026-12-15
REMOVED = ["ShadedBackground", "GlyphForeground", "ReadOnlyBackground", "MenuSelectedBackground", "MenuSelectedText",
           "MenuBorder", "ToolStripBackground", "ToolStripText", "StatusBarBackground", "StatusBarText", "InactiveSelection",
           "InactiveSelectionText", "HoverBackground", "AccentReady", "AccentWarningBackground", "AnalogRangeBackground",
           "AnalogRangeField", "AnalogRangeDot", "AnalogRangeAxis", "AnalogRangeLimit", "MeterTrough", "MeterLow", "MeterMid",
           "MeterHigh", "MeterPeak", "MeterText", "EmulatorViewport", "OsdStickyInput", "OsdCurrentAndPreviousInput"]
# the windows shot besides the main one: the tool windows by the names --show takes, the others by
# the window's own names for them
WINDOWS = ["ram-watch", "ram-search", "hex", "lua", "tastudio", "themesWindow", "messagesWindow", "displayWindow",
           "controllerConfigWindow", "hotkeyConfigWindow",
           "customizeWindow", "soundWindow", "tastudioSettingsWindow", "macroToolWindow"]

with open(dark, encoding="utf-8") as f:
    colours = json.load(f)["colors"]
check(not set(REMOVED) & set(colours), "the built-in Dark theme no longer gives any of the roles taken out",
      sorted(set(REMOVED) & set(colours)))
old = dict(colours, **{r: "#FF00FF" for r in REMOVED})

folder = os.path.join(work, "themes")
os.makedirs(folder)
theme_file = os.path.join(folder, "Probe.chimeraTheme.json")
script = os.path.join(work, "probe.lua")
with open(script, "w") as f:
    f.write("""chimera.customize.neverAskSave = true
chimera.themes.folder = os.getenv("PROBE_THEMES")
chimera.themes.current = "Probe"
-- the theme on before the windows are shown: TAStudio's roll, shown in the same moment, could keep the colours of the theme before
local chosen = os.time()
while os.time() < chosen + 2 do emu.yield() end
for _, name in ipairs({%s}) do chimera.toolWindows.show(name) end
io.stderr:write("theme probe: current " .. chimera.themes.current .. ", not loaded [" .. chimera.themes.failures .. "]\\n")
while true do emu.yield() end
""" % ", ".join('"%s"' % w for w in WINDOWS))


def run(name, theme):
    """the window run with Probe as given; {window: PNG bytes}, or None when it did not run"""
    with open(theme_file, "w", encoding="utf-8") as f:
        json.dump({"name": "Probe", "author": "a test", "dark": True, "colors": theme}, f, indent="\t")
    out_folder = os.path.join(work, name)
    os.makedirs(out_folder)
    shot = os.path.join(out_folder, "window.png")
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", ALSOFT_DRIVERS="null",
               PROBE_THEMES=folder, CHIMERA_QT_CONFIG=os.path.join(work, "settings.json"),
               CHIMERA_QT_CACHE=os.path.join(work, "cache"), CHIMERA_QT_RECOVERY=os.path.join(work, "recovery"),
               CHIMERA_QT_HASHES=os.path.join(work, "file-hashes.txt"))
    if os.path.exists(env["CHIMERA_QT_CONFIG"]):
        os.remove(env["CHIMERA_QT_CONFIG"])
    try:
        done = subprocess.run([chimera, project, package, "--lua", script, "--measure", "6", "--screenshot", shot],
                              env=env, capture_output=True, text=True, timeout=120)
        out = done.stdout + done.stderr
    except subprocess.TimeoutExpired:
        out = "the window was still running after 120 seconds"
    said = [line for line in out.splitlines() if line.startswith("theme probe: ")]
    print("[%s] %s" % (name, said[-1] if said else "the script said nothing"))
    check(any("current Probe, not loaded []" in line for line in said), "[%s] the theme Probe loaded and is on" % name, said)
    if "screenshot: saved" not in out:
        check(False, "[%s] the window ran and was shot" % name, out[-2000:])
        return None
    shots = {}
    for f in sorted(os.listdir(out_folder)):
        if f.endswith(".png"):
            with open(os.path.join(out_folder, f), "rb") as png:
                shots[f] = png.read()
    check(len(shots) == len(WINDOWS) + 1, "[%s] the main window and the %d others were shot" % (name, len(WINDOWS)), sorted(shots))
    return shots


def compare(a, b, what):
    if a is None or b is None:
        return
    differ = sorted(f for f in set(a) | set(b) if a.get(f) != b.get(f))
    check(not differ, what, "pictures that differ: " + ", ".join(differ))


plain = run("plain", colours)
again = run("plain-again", colours)
compare(plain, again, "the same theme draws every window the same twice")
compare(plain, run("old-file", old), "a theme file that still gives the roles taken out, in magenta, draws every window the same")
sys.exit(1 if failures else 0)
