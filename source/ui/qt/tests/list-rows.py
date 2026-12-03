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
#   list-rows.py <folder of the window's QML>
import os
import re
import sys

folder = sys.argv[1]
failures = 0
lists = 0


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

print("%d lists with rows given a width" % lists)
print("%s: %d failed" % ("FAIL" if failures or lists == 0 else "PASS", failures))
sys.exit(1 if failures or lists == 0 else 0)
