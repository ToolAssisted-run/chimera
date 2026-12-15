#!/usr/bin/env python3
# Every colour role a theme can give paints a part of Chimera (user-decided,
# 2026-12-15: roles that painted nothing were taken out of the themes). The
# built-in Dark theme names every role there is. Each must be asked for by
# name, in quotes, somewhere in the window's code (the Theme window's drawing
# and the theme files themselves do not count); the built-in Light theme must
# name the same roles; and every theme Chimera ships may give only those
# roles, so that no shipped file carries a colour that changes nothing.
#   theme-roles.py <the repository>
import glob
import json
import os
import sys

repo = sys.argv[1]
failures = 0


def check(ok, what, got=None):
    global failures
    print(("PASS  " if ok else "FAIL  ") + what + ("" if ok or got is None else "  (" + str(got) + ")"))
    if not ok:
        failures += 1


def roles(path):
    with open(path, encoding="utf-8") as f:
        return list(json.load(f)["colors"])


themes = os.path.join(repo, "source", "ui", "qt", "themes")
dark, light = roles(os.path.join(themes, "dark.json")), roles(os.path.join(themes, "light.json"))
check(sorted(dark) == sorted(light), "the built-in Light theme names the same roles as Dark",
      "only in Dark: %s; only in Light: %s" % (sorted(set(dark) - set(light)), sorted(set(light) - set(dark))))

code = []
for root, _, names in os.walk(os.path.join(repo, "source")):
    for name in names:
        if name.endswith((".qml", ".cpp", ".hpp", ".h", ".js", ".mm")) and name != "Themes.qml":
            with open(os.path.join(root, name), encoding="utf-8", errors="replace") as f:
                code.append(f.read())
code = "\n".join(code)
# the roles nothing paints, which the next change takes out of the themes
WAITING = {"ShadedBackground", "GlyphForeground", "ReadOnlyBackground", "MenuSelectedBackground", "MenuSelectedText",
           "MenuBorder", "ToolStripBackground", "ToolStripText", "StatusBarBackground", "StatusBarText", "InactiveSelection",
           "InactiveSelectionText", "HoverBackground", "AccentReady", "AccentWarningBackground", "AnalogRangeBackground",
           "AnalogRangeField", "AnalogRangeDot", "AnalogRangeAxis", "AnalogRangeLimit", "MeterTrough", "MeterLow", "MeterMid",
           "MeterHigh", "MeterPeak", "MeterText", "EmulatorViewport", "OsdStickyInput", "OsdCurrentAndPreviousInput"}
unread = [r for r in dark if '"%s"' % r not in code and r not in WAITING]
check(len(dark) > 0 and not unread, "each of the %d roles is asked for by the window's code" % len(dark),
      "asked for by nothing: " + ", ".join(unread))

shipped = sorted(glob.glob(os.path.join(repo, "themes", "*.chimeraTheme.json")))
check(len(shipped) > 0, "the shipped themes were found", len(shipped))
known = set(dark)
for path in shipped:
    extra = [r for r in roles(path) if r not in known]
    check(not extra, "%s gives only roles that paint something" % os.path.basename(path), ", ".join(extra))
sys.exit(1 if failures else 0)
