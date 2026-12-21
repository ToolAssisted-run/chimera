#!/usr/bin/env python3
# Every list of the window's ends its rows where its scroll bar begins, not
# under it (issue 724): a row picked, or a row with a colour of its own, was
# drawn under the bar down the list's side. The window tests measure the
# lists they show (the Core Manager's, the Firmware window's, New Project's,
# RAM Watch's, the Lua Console's, TAStudio's branches and markers); this
# reads the QML of every window, and of Chimera's own file chooser, for all
# of them: a ListView with a scroll bar down its side has a rowWidth that
# leaves the bar's room while the bar is shown, and a row given a width is
# given that one (or, for a list that scrolls sideways too, a content width
# made from it). A row with no width of its own is only as wide as what it
# holds, and is left alone.
#
# A list whose columns can be wider than it scrolls sideways, with a scroll
# bar along its bottom (issue 796): RAM Watch's, RAM Search's, the Firmware
# window's, New Project's firmware table, Pre-Compiled Modules' and Project
# Files'. Its rows are as wide as its columns, or as its rows' room when they
# fit; that bar is there while the columns are wider than the room; the last
# row scrolls above it (a bottom margin as tall) and the last column out from
# under the bar down the side (a right margin as wide); its headings move
# sideways with the rows. How far it scrolls, that bar and the right margin
# do not go by whether the bar down the side shows: that bar shows or not as
# the scrolling room changes, a binding loop the window tests refuse.
#
# A list whose rows pass under its bar along the bottom (one with that bar
# and a bottom margin) says what colour its rows lie on, underBars, which
# its scroll bars draw under their groove, so the rows are not seen through
# a bar (issue 826).
#   list-rows.py <folder of the window's QML>
import os
import re
import sys

folder = sys.argv[1]
failures = 0
lists = 0
under = 0


def check(ok, what):
    global failures
    print(("PASS  " if ok else "FAIL  ") + what)
    if not ok:
        failures += 1


def block(text, at):
    """the end of the braces opened at text[at] ("{"), matched"""
    depth = 0
    for i in range(at, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return i + 1
    return len(text)


def own_lines(body):
    """the lines of an object's own level: none inside the objects it holds"""
    out, depth = [], 0
    for line in body.split("\n")[1:]:
        if depth == 0:
            out.append(line.strip())
        depth += line.count("{") - line.count("}")
    return out


def own_object(body, key):
    """the object given to one of an object's own properties ("delegate: Rectangle { ... }"), or None"""
    depth, at = 0, 0
    for line in body.split("\n"):
        if depth == 1 and re.match(r"\s*" + key + r": [A-Za-z.]+ \{", line):
            start = at + line.index("{")
            return body[at:block(body, start)]
        depth += line.count("{") - line.count("}")
        at += len(line) + 1
    return None


# the lists whose columns can be wider than they are, by file and object name (issue 796, issue 861)
sideways_lists = {("RamWatch.qml", "ramWatchList"), ("RamSearch.qml", "ramSearchList"), ("FirmwareConfig.qml", "firmwareList"),
                  ("NewProject.qml", "firmwareList"), ("PrecompiledModules.qml", "precompiledList"),
                  ("ProjectFiles.qml", "projectFileList"), ("LuaConsole.qml", "luaFunctionsList")}
sideways_found = set()


def check_sideways(text, body, mine, what, lid):
    """a list that scrolls sideways: its bar along the bottom, its margins, and headings that follow it"""
    content = [l for l in mine if l.startswith("contentWidth:")]
    check(len(content) == 1 and "columnsWidth" in content[0] and ".visible" not in content[0] and "rowWidth" not in content[0],
          what + ": it scrolls as far as its columns reach, whether the bar down the side shows or not")
    across = [l for l in mine if l.startswith("ScrollBar.horizontal:")]
    check(len(across) == 1 and "policy:" in across[0] and "rowWidth" not in across[0],
          what + ": a scroll bar along its bottom, there while the columns are wider")
    bottom = [l for l in mine if l.startswith("bottomMargin:")]
    check(len(bottom) == 1 and ".height" in bottom[0], what + ": its last row scrolls above that bar")
    right = [l for l in mine if l.startswith("rightMargin:")]
    check(len(right) == 1 and ".width" in right[0] and ".visible" not in right[0],
          what + ": its last column scrolls out from under the bar down the side")
    check(lid is not None and ("x: -" + lid + ".contentX") in text, what + ": its headings move sideways with its rows")


files = sorted(os.path.join(d, f) for d, _, names in os.walk(folder) if os.sep + "tests" not in d
               for f in names if f.endswith(".qml"))
for path in files:
    text = open(path, encoding="utf-8").read()
    name = os.path.relpath(path, folder)
    for m in re.finditer(r"\bListView \{", text):
        body = text[m.start():block(text, m.end() - 1)]
        mine = own_lines(body)
        if not any(l.startswith("ScrollBar.vertical:") for l in mine):
            continue
        ids = [l[4:].strip() for l in mine if l.startswith("id: ")]
        what = "%s:%d (%s)" % (name, text.count("\n", 0, m.start()) + 1, ids[0] if ids else "a list")
        if any(l.startswith("ScrollBar.horizontal:") for l in mine) and any(l.startswith("bottomMargin:") for l in mine):
            under += 1
            check(any(l.startswith("readonly property color underBars:") for l in mine),
                  what + ": its rows pass under its bar along the bottom, and it says what colour they lie on (underBars)")
        d = own_object(body, "delegate")
        if d is None:
            continue
        row = own_lines(d)
        widths = [l for l in row if l.startswith("width:")]
        if not widths:
            continue
        lists += 1
        room = [l for l in mine if re.match(r"readonly property real rowWidth: width - \(", l)]
        check(len(room) == 1 and ".visible" in room[0] or len(room) == 1 and ".size < 1" in room[0],
              what + ": its rows' room leaves the scroll bar's while it is shown")
        content = [l for l in mine if l.startswith("contentWidth:")]
        sideways = "contentWidth" in widths[0] and content and "rowWidth" in content[0]
        check("rowWidth" in widths[0] or sideways, what + ": a row is as wide as that room (" + widths[0] + ")")
        names = [l[len("objectName: "):].strip().strip('"') for l in mine if l.startswith("objectName: ")]
        key = (os.path.basename(path), names[0] if names else "")
        if key in sideways_lists:
            sideways_found.add(key)
            check("columnsWidth" in widths[0] and "rowWidth" in widths[0],
                  what + ": its rows are as wide as its columns, which can be wider than it (" + widths[0] + ")")
            check_sideways(text, body, mine, what, ids[0] if ids else None)

for f, n in sorted(sideways_lists - sideways_found):
    check(False, "%s (%s): not found, or its rows are given no width" % (f, n))
print("%d lists with rows given a width, %d of them scrolling sideways; %d with rows passing under a bar along the bottom"
      % (lists, len(sideways_found), under))
print("%s: %d failed" % ("FAIL" if failures or lists == 0 else "PASS", failures))
sys.exit(1 if failures or lists == 0 else 0)
