#!/usr/bin/env python3
# Every menu of the window gives each of its items a letter of its own, in
# every language (decided 2026-12-15). The letter is the one after "&" in an
# item's text: with the menu open, pressing it runs the item. When two items
# of one menu share a letter, the key moves between them and runs neither,
# so a person who works the menus from the keyboard cannot reach either.
#
# This reads the QML of every window for its menus: a menu bar (its items
# are the menus in it), a Menu, and a menu of Chimera's own made in a file of
# its own (EmulatorMenu.qml and the like). An item is anything in a menu
# whose text or title is a text key, a submenu by its title, and the rows an
# Instantiator in the menu makes. An item whose text is one of two keys (a
# "?:" choice) is either one, and must not share a letter with any other
# item in either case. Items that only some machines show are counted as
# always there: the letters must be distinct whatever is shown. Then, for
# each table in languages/, it takes each item's letter from that table's
# text (English's where the table has none) and fails on any letter that
# two items of one menu share, naming the language, the menu and both texts.
#   menu-letters.py <folder of the window's QML> <folder of the language tables>
import json
import os
import re
import sys

qml_folder, languages_folder = sys.argv[1], sys.argv[2]
failures = 0


def strip_comments(text):
    """the QML with its comments blanked out, strings kept, offsets kept"""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c in "\"'`":
            j = i + 1
            while j < n and text[j] != c:
                j += 2 if text[j] == "\\" else 1
            out.append(text[i:j + 1])
            i = j + 1
        elif text.startswith("//", i):
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            i = j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r"[^\n]", " ", text[i:j]))
            i = j
        else:
            out.append(c)
            i += 1
    return "".join(out)


def match_brace(text, at):
    """the offset just past the brace that closes the one at text[at]"""
    depth = 0
    i = at
    while i < len(text):
        c = text[i]
        if c in "\"'`":
            j = i + 1
            while j < len(text) and text[j] != c:
                j += 2 if text[j] == "\\" else 1
            i = j + 1
            continue
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                return i + 1
        i += 1
    return len(text)


class Node:
    def __init__(self, kind, prop, start, end, line):
        self.kind = kind  # the QML type
        self.prop = prop  # the property it is the value of ("delegate"), or None
        self.start, self.end, self.line = start, end, line
        self.children = []
        self.own = ""  # its text without its children's


OBJECT = re.compile(r"(?:(component)\s+(\w+)\s*:\s*|(\w+)\s*:\s*)?([A-Z][\w.]*)\s*$")


def parse(text, start, end, line_of, components):
    """the objects declared between start and end, each with its children"""
    nodes = []
    own = []
    i = start
    last = start
    while i < end:
        c = text[i]
        if c in "\"'`":
            j = i + 1
            while j < end and text[j] != c:
                j += 2 if text[j] == "\\" else 1
            i = j + 1
            continue
        if c != "{":
            i += 1
            continue
        close = match_brace(text, i)
        head = text[last:i]
        m = OBJECT.search(head)
        if m is None:
            # a block of script: part of the text it is in
            i = close
            continue
        own.append(text[last:last + m.start()])
        node = Node(m.group(4), m.group(3), i, close, line_of(i))
        children, node.own = parse(text, i + 1, close - 1, line_of, components)
        node.children = children
        if m.group(1):
            # an inline component: a name for a type, not an object here
            components[m.group(2)] = node
        else:
            nodes.append(node)
        last = i = close
    own.append(text[last:end])
    return nodes, "".join(own)


def keys_of(node, prop):
    """the text keys of the object's own text or title"""
    m = re.search(r"(?:^|[\s;{])" + prop + r"\s*:\s*([^\n;]*)", node.own)
    if not m:
        return []
    return re.findall(r'qsTrId\("([^"]+)"\)', m.group(1))


# every window's QML, and the menu types made of a file of their own
files = {}
for name in sorted(os.listdir(qml_folder)):
    if name.endswith(".qml"):
        with open(os.path.join(qml_folder, name), encoding="utf-8") as f:
            files[name] = strip_comments(f.read())
roots = {}
inline = {}
ids = {}
for name, text in files.items():
    starts = [0]
    for k, c in enumerate(text):
        if c == "\n":
            starts.append(k + 1)

    def line_of(at, starts=starts):
        lo, hi = 0, len(starts) - 1
        while lo < hi:
            mid = (lo + hi + 1) // 2
            if starts[mid] <= at:
                lo = mid
            else:
                hi = mid - 1
        return lo + 1

    components = {}
    nodes, _ = parse(text, 0, len(text), line_of, components)
    inline[name] = components
    roots[name] = nodes[0] if nodes else None
    ids[name] = {}
    stack = list(nodes) + list(components.values())
    while stack:
        node = stack.pop()
        m = re.search(r"(?:^|[\s;{])id\s*:\s*(\w+)", node.own)
        if m:
            ids[name][m.group(1)] = node
        stack.extend(node.children)


def base_kind(kind, name, seen=()):
    """what a type is made from, through the window's own types"""
    if kind in seen:
        return kind
    if kind in inline[name]:
        return base_kind(inline[name][kind].kind, name, seen + (kind,))
    if kind + ".qml" in files and roots[kind + ".qml"] is not None:
        return base_kind(roots[kind + ".qml"].kind, kind + ".qml", seen + (kind,))
    return kind


def is_menu(node, name):
    return base_kind(node.kind, name) in ("Menu", "MenuBar")


def title_keys(node, name):
    """a submenu's title: its own, or that of the file its type is"""
    keys = keys_of(node, "title")
    if not keys and node.kind + ".qml" in files:
        keys = keys_of(roots[node.kind + ".qml"], "title")
    return keys


def items_of(menu, name):
    """each item of a menu, as (the keys of its text, its line)"""
    items = []

    def walk(children, in_menu):
        for child in children:
            # a menu's delegate is the template its items are drawn with
            if in_menu and child.prop == "delegate":
                continue
            if base_kind(child.kind, name) == "Menu":
                items.append((title_keys(child, name), child.line))
            elif child.kind in ("Instantiator", "Repeater"):
                walk(child.children, False)
            else:
                keys = keys_of(child, "text")
                # an item made from an action declared elsewhere in the file
                made_from = re.search(r"(?:^|[\s;{])action\s*:\s*(\w+)", child.own)
                if not keys and made_from and made_from.group(1) in ids[name]:
                    keys = keys_of(ids[name][made_from.group(1)], "text")
                if keys:
                    items.append((keys, child.line))

    walk(menu.children, True)
    return items


menus = []


def find_menus(nodes, name):
    for node in nodes:
        if is_menu(node, name):
            menus.append((name, node, items_of(node, name)))
        find_menus(node.children, name)


for name in files:
    if roots[name] is not None:
        find_menus([roots[name]], name)
    for component in inline[name].values():
        find_menus([component], name)

tables = {}
for name in sorted(os.listdir(languages_folder)):
    if name.endswith(".json"):
        with open(os.path.join(languages_folder, name), encoding="utf-8") as f:
            tables[name[:-5]] = json.load(f)["texts"]
english = tables["en"]


def letter(text):
    """the letter after a single "&", lower case; None when there is none"""
    if not isinstance(text, str):
        return None
    i = 0
    while i < len(text) - 1:
        if text[i] == "&":
            if text[i + 1] == "&":
                i += 2
                continue
            return text[i + 1].lower()
        i += 1
    return None


lettered = 0
for name, menu, items in menus:
    if sum(1 for keys, _ in items for key in keys if letter(english.get(key, "")) is not None) > 0:
        lettered += 1
print(f"{len(menus)} menus read, {lettered} with letters, {len(tables)} languages")
if lettered < 20:
    print(f"FAIL  only {lettered} menus with letters were found: the reading of the QML is broken")
    failures += 1

for language, table in tables.items():
    repeats = 0
    for name, menu, items in menus:
        title = title_keys(menu, name)
        where = f"{name}:{menu.line}" + (f" ({english.get(title[0], title[0])})" if title else "")
        for a in range(len(items)):
            for b in range(a + 1, len(items)):
                for ka in items[a][0]:
                    for kb in items[b][0]:
                        if ka == kb:
                            continue
                        ta, tb = table.get(ka, english.get(ka, "")), table.get(kb, english.get(kb, ""))
                        la, lb = letter(ta), letter(tb)
                        if la is not None and la == lb:
                            print(f"FAIL  {language}: {where}: \"{ta}\" ({ka}) and \"{tb}\" ({kb}) both use '{la}'")
                            repeats += 1
    if repeats == 0:
        print(f"PASS  {language}: every menu's letters are its own")
    failures += repeats

print("menu letters:", "PASS" if failures == 0 else f"FAIL ({failures})")
sys.exit(1 if failures else 0)
