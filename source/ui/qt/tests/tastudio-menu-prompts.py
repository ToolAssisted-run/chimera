#!/usr/bin/env python3
# The rows of TAStudio's right-click menus that ask for a number or a line of
# text open a dialog made from FieldDialog (TextPrompt, NumberPrompt or
# FieldDialog itself), whose field has the keyboard with its text selected
# when it opens from a menu (issue 747; "menu prompts" tests those dialogs
# opened from menus like these). And no dialog with a field in TAStudio's or
# the main window is a plain Dialog, which would leave the keyboard where the
# menu put it back. This reads the QML.
#   tastudio-menu-prompts.py <folder of the window's QML>
import os
import re
import sys

folder = sys.argv[1]
failures = 0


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


def object_with_id(text, name):
    """the type and the text of the object whose id is name"""
    m = re.search(r"\bid:\s*%s\b" % re.escape(name), text)
    if m is None:
        return None, ""
    # the object is the innermost "Type {" before its id whose braces hold the id
    for o in reversed(list(re.finditer(r"([A-Z]\w*)\s*\{", text[:m.start()]))):
        body = block(text, o.start())
        if text.find("{", o.start()) + len(body) > m.start():
            return o.group(1), body
    return None, ""


tastudio = open(os.path.join(folder, "TAStudio.qml"), encoding="utf-8").read()
field_dialogs = ("FieldDialog", "TextPrompt", "NumberPrompt")
rows = [
    ("rowMenu", "tastudio.insert_of_frames"),
    ("rowMenu", "tastudio.clone_times"),
    ("rowMenu", "tastudio.set_marker_with_text"),
    ("branchMenu", "tastudio.add_with_text"),
    ("branchMenu", "tastudio.update_with_text"),
    ("branchMenu", "tastudio.edit_text"),
    ("markerMenu", "tastudio.edit_text"),
    ("markerMenu", "tastudio.edit_frame_alt_drag"),
]
for menu, row in rows:
    kind, text = object_with_id(tastudio, menu)
    line = next((l for l in text.splitlines() if 'qsTrId("%s")' % row in l), "")
    opened = re.search(r"onTriggered:\s*(\w+)\.open(?:For|With)?\(", line)
    dialog = opened.group(1) if opened else None
    dialog_kind = object_with_id(tastudio, dialog)[0] if dialog else None
    check(kind == "Menu" and dialog_kind in field_dialogs,
          "%s's row %s opens %s, a %s" % (menu, row, dialog, dialog_kind))

_, row_menu_text = object_with_id(tastudio, "rowMenu")
row_menu_keys = re.findall(r'qsTrId\("([^"]+)"\)', row_menu_text)
expected_row_menu = [
    "common.copy",
    "tastudio.paste",
    "tastudio.paste_insert",
    "common.cut",
    "common.clear",
    "tastudio.delete",
    "tastudio.insert",
    "tastudio.insert_of_frames",
    "tastudio.clone",
    "tastudio.clone_times",
    "tastudio.set_markers",
    "tastudio.set_marker_with_text",
    "tastudio.remove_markers",
    "tastudio.deselect",
    "tastudio.select_between_markers",
    "tastudio.clear_greenzone",
    "tastudio.cancel_seek",
    "tastudio.truncate_movie",
    "tastudio.branch",
]
check(row_menu_keys == expected_row_menu,
      "rowMenu puts editing actions first before markers and navigation (%s)" % (row_menu_keys,))

for name in ("TAStudio.qml", "Main.qml"):
    text = open(os.path.join(folder, name), encoding="utf-8").read()
    for m in re.finditer(r"(?<![\w.])Dialog\s*\{", text):
        body = block(text, m.start())
        ident = re.search(r"\bid:\s*(\w+)", body)
        has_field = re.search(r"\b(TextField|SpinBox)\s*\{", body) is not None
        check(not has_field, "%s: %s is a plain Dialog %s" % (name, ident.group(1) if ident else "?",
                                                                "with a field" if has_field else "without a field"))

print("%d failed" % failures)
sys.exit(1 if failures else 0)
