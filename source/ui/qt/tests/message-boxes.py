#!/usr/bin/env python3
# Every dialog of the window's whose content is one message is a MessageBox
# (MessageBox.qml, issue 764): as wide as its message up to a limit, where the
# message wraps, in the middle of its window. A plain Dialog holding one Label
# is as wide as that Label's text on one line, up to the whole window; the
# Export Core Log question was. And no MessageBox is given a width of its own,
# which would undo that. "message box sizes" opens them and measures them; this
# reads the QML of every window.
#   message-boxes.py <folder of the window's QML>
import os
import re
import sys

folder = sys.argv[1]
failures = 0
checked = 0


def check(ok, what):
    global failures
    print(("PASS  " if ok else "FAIL  ") + what)
    if not ok:
        failures += 1


def block(text, at):
    """the text from the brace at or after at to its matching brace"""
    start = text.find("{", at)
    depth = 0
    for i in range(start, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[start:i + 1]
    return text[start:]


def children(body):
    """the types of the objects declared directly in an object's body, not
    those given to a property (footer: DialogButtonBox { ... })"""
    found = []
    depth = 0
    i = 0
    while i < len(body):
        c = body[i]
        if c == "{":
            if depth == 1:
                line = body[body.rfind("\n", 0, i) + 1:i]
                m = re.match(r"\s*([A-Z][\w.]*)\s*$", line)
                if m:
                    found.append(m.group(1))
            depth += 1
        elif c == "}":
            depth -= 1
        i += 1
    return found


def own(body):
    """an object's body without what is inside the objects it holds"""
    out = []
    depth = 0
    for c in body:
        if c == "{":
            depth += 1
        if depth <= 1:
            out.append(c)
        if c == "}":
            depth -= 1
    return "".join(out)


names = sorted(n for n in os.listdir(folder) if n.endswith(".qml"))
names += sorted("dialogs/" + n for n in os.listdir(os.path.join(folder, "dialogs")) if n.endswith(".qml"))
for name in names:
    if name == "MessageBox.qml":
        continue
    text = open(os.path.join(folder, name), encoding="utf-8").read()
    for m in re.finditer(r"(?<![\w.])(Dialog|MessageBox)\s*\{", text):
        body = block(text, m.start())
        ident = re.search(r"\bid:\s*(\w+)", body)
        what = "%s: %s" % (name, ident.group(1) if ident else "?")
        kids = children(body)
        if m.group(1) == "Dialog":
            if kids in (["Label"], ["Text"]):
                checked += 1
                check(False, "%s is a plain Dialog holding one %s; it should be a MessageBox" % (what, kids[0]))
        else:
            checked += 1
            sized = re.search(r"^\s*(width|implicitWidth|contentWidth)\s*:", own(body), re.M)
            check(kids == [] and sized is None,
                  "%s is a MessageBox, its message its text, no width of its own%s"
                  % (what, (" (it holds " + ", ".join(kids) + ")") if kids else (" (it sets " + sized.group(1) + ")") if sized else ""))

# the window's message dialogs counted: a rename that hides them all fails here
check(checked >= 12, "%d message dialogs read" % checked)
print("%d failed" % failures)
sys.exit(1 if failures else 0)
