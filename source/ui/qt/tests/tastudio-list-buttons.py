#!/usr/bin/env python3
# TAStudio's Branches and Markers panels each have a button that deletes the
# rows picked in their list (issue 692: Markers had one, Branches did not).
# This reads TAStudio.qml: in each panel's row of buttons, a button with the
# Delete picture, whose tip names the panel's Delete hotkey, which is enabled
# by a property of the window, and which runs the view model's command for
# the rows picked in that panel's list. The removal and its Undo are the view
# models' and are tested there (test_vm.cpp, removeRows and removeMarkerRows).
#   tastudio-list-buttons.py <folder of the window's QML>
import os
import re
import sys

source = open(os.path.join(sys.argv[1], "TAStudio.qml"), encoding="utf-8").read()
failures = 0


def check(ok, what):
    global failures
    print(("PASS  " if ok else "FAIL  ") + what)
    if not ok:
        failures += 1


def panel(title):
    """the text of the GroupFrame titled qsTrId(title), up to the next GroupFrame"""
    at = source.find('title: qsTrId("%s")' % title)
    if at < 0:
        return ""
    end = source.find("GroupFrame {", at)
    return source[at:end if end >= 0 else len(source)]


def buttons(text):
    """each IconButton { ... } in the text, braces matched"""
    found, pos = [], 0
    while True:
        at = text.find("IconButton {", pos)
        if at < 0:
            return found
        depth, i = 0, at + len("IconButton ")
        while i < len(text):
            depth += {"{": 1, "}": -1}.get(text[i], 0)
            i += 1
            if depth == 0:
                break
        found.append(text[at:i])
        pos = i


def function(name):
    m = re.search(r"function %s\(\)\s*\{(.*)\}" % name, source)
    return m.group(1) if m else ""


for title, hotkey, command, listId in (("tastudio.branches", "Delete Branch", "removeRows", "branchList"),
                                         ("tastudio.markers", "Delete Marker", "removeMarkerRows", "markerList")):
    text = panel(title)
    check(text != "", "TAStudio.qml has the %s panel" % title)
    delete = [b for b in buttons(text) if "icons/Delete.png" in b]
    check(len(delete) == 1, "the %s panel has one Delete button" % title)
    if len(delete) != 1:
        continue
    b = delete[0]
    check('tas.bindingName("%s")' % hotkey in b, "its tip names the %s hotkey" % hotkey)
    enabled = re.search(r"enabled:\s*tas\.(\w+)", b)
    check(enabled is not None and re.search(r"readonly property bool %s:" % enabled.group(1), source) is not None,
          "it is enabled by a property of the window")
    clicked = re.search(r"onClicked:\s*tas\.(\w+)\(\)", b)
    body = function(clicked.group(1)) if clicked else ""
    check('"%s"' % command in body and "%s.selection" % listId in body,
          "it runs %s for the rows picked in %s" % (command, listId))
print("%d failed" % failures)
sys.exit(1 if failures else 0)
