#!/usr/bin/env python3
"""Every change made to the machine that its movie does not hold goes through
one engine function, ce_session::changedOutsideMovie, which records the frame
(user-decided, 2026-12-02; docs/state-manager.md). This keeps it so, with the
lists in tools/machine-changes.txt:

1. Every function engine.h declares (each CE_API line, read whole) that takes
   a session it may change - a `ce_session *` that is not const - is in
   exactly one of the first five lists. A new one fails until it is put in one.
2. Each function in "records a change" does: its body calls
   changedOutsideMovie, or another function of that list.
3. The engine's own ways into the machine (writing its memory through a
   domain's pointer, a bus poke, a register, a game property, a state load, a
   core window's request) are used only in the functions named for them
   below, and those that change the machine record it.
4. Each call of the two state loads that record a change, and of the two that
   load a state the movie made, is in a function the last two lists name, as
   many times as they say: a load of the movie's own state that went through
   the first pair, or another's through the second, fails.
5. Nothing outside the engine writes through a domain's pointer.

Usage: check-machine-changes.py <repository root>. Prints each thing that is
wrong and exits 1, or prints one line and exits 0.
"""
import os
import re
import sys

root = sys.argv[1] if len(sys.argv) > 1 else "."
engine_h = os.path.join(root, "source/engine/include/chimera/engine.h")
engine_src = os.path.join(root, "source/engine/source")

lists = {}
current = None
for line in open(os.path.join(root, "tools/machine-changes.txt"), encoding="utf-8"):
    line = line.strip()
    if not line or line.startswith("#"):
        continue
    if line.startswith("[") and line.endswith("]"):
        current = line[1:-1]
        lists[current] = []
        continue
    lists[current].append(line)

CHANGES = set(lists["records a change"])
KINDS = ["records a change", "loads a state of the movie", "plays the movie or keeps its states",
         "changes nothing of the machine", "through the functions above"]
RECORDING_LOADS = ["ce_session_load_state", "ce_session_state_load_file"]
MOVIE_LOADS = ["ce_session_load_movie_state", "ce_session_movie_state_load_file"]

# the engine's ways into the machine, and the functions that may use each
INSIDE = [
    # the pointers a game property is written through are given to the
    # properties when the session opens, and written only by properties.write
    (r"\bmdPtr\(", {"ce_session_domain_write", "ce_session_domain_ptr", "domainReadView", "domainReadCopy", "openSession",
                    "ce_session_freeze"}),
    (r"\bbusPoke\(", {"ce_session_bus_poke"}),
    (r"\bregSet\(", {"ce_session_register_set"}),
    (r"\bproperties\.write(Text)?\(", {"ce_session_property_set", "ce_session_property_set_text", "ce_session::applyFreezes"}),
    # the greenzone's own restores, states of the movie; and the two loads
    # behind the four C functions, which record it (or not) there
    (r"\bwbx_load_state\(", {"loadState", "stateLoadFile", "StateHistory::restore", "StateHistory::restoreSpilled",
                             "StateHistory::restoreFailed", "StateHistory::loadAnchorOf",
                             # a marker's state kept beside the history (2026-12-15)
                             "StateHistory::restoreKept"}),
    (r"\bwindowRequest\(", {"ce_session_window_request"}),
    # a core's own Lua function (issue 711)
    (r"\bfunctionRequest\(", {"ce_session_call_function"}),
]
# of those, the ones that make a change, and so must record it
RECORDS = {"ce_session_domain_write", "ce_session_bus_poke", "ce_session_register_set", "ce_session_property_set",
           "ce_session_property_set_text", "ce_session::applyFreezes", "ce_session_window_request",
           "ce_session_call_function"}

wrong = []

# 1. engine.h, every declaration
text = open(engine_h).read()
declarations = list(re.finditer(r"^CE_API\s+[^;{]*?\b(\w+)\s*\(([^;]*?)\)\s*;", text, re.S | re.M))
if len(declarations) != len(re.findall(r"^CE_API\b", text, re.M)):
    wrong.append("engine.h has %d CE_API lines and %d were read: a declaration this cannot read"
                 % (len(re.findall(r"^CE_API\b", text, re.M)), len(declarations)))
declared = {}
for m in declarations:
    if re.search(r"(?<!const )\bce_session\s*\*", m.group(2)):
        declared[m.group(1)] = m.group(2)
for name in sorted(declared):
    homes = [k for k in KINDS if name in lists[k]]
    if len(homes) != 1:
        wrong.append("%s takes a session it may change and is in %d of the lists in tools/machine-changes.txt"
                     % (name, len(homes)))
for k in KINDS:
    for name in sorted(set(lists[k]) - set(declared)):
        wrong.append("%s is in \"%s\", and engine.h declares no such function taking a session it may change" % (name, k))


def functions(path):
    """Each function defined in a file, with its body, by the house style: a
    definition starts in the line's first column and ends at the first line
    that is a closing brace alone."""
    lines = open(path, encoding="utf-8", errors="replace").read().split("\n")
    out, name, body = [], None, []
    for line in lines:
        m = re.match(r"^(?:[A-Za-z_][\w:<>,\s\*&]*?[\s\*&])?((?:\w+::)*~?\w+)\s*\(", line)
        if name is None and m and not line.rstrip().endswith(";") and not re.match(r"^(return|if|else|for|while)\b", line):
            name, body = m.group(1), [line]
            continue
        if name is not None:
            body.append(line)
            if line == "}":
                out.append((name, "\n".join(body)))
                name = None
    return out


engine = {}
for f in sorted(os.listdir(engine_src)):
    if f.endswith(".cpp"):
        for name, body in functions(os.path.join(engine_src, f)):
            engine.setdefault(name, []).append((f, body))

# 2. those that change the machine say so
for name in sorted(CHANGES):
    bodies = engine.get(name, [])
    if not bodies:
        wrong.append("%s is not defined in the engine" % name)
    elif "changedOutsideMovie(" not in bodies[0][1] and not any(
            re.search(r"\b%s\(" % other, bodies[0][1]) for other in CHANGES if other != name):
        wrong.append("%s changes the machine and does not say so (changedOutsideMovie)" % name)

# 3. the engine's ways into the machine
for pattern, allowed in INSIDE:
    for name, places in engine.items():
        for f, body in places:
            if not re.search(pattern, body):
                continue
            if name not in allowed:
                wrong.append("%s (%s) reaches the machine (%s): changes go through the engine's functions that record them"
                             % (name, f, pattern.replace("\\b", "").replace("\\", "")))
            elif name in RECORDS and "changedOutsideMovie(" not in body:
                wrong.append("%s (%s) changes the machine and does not say so (changedOutsideMovie)" % (name, f))


# 4 and 5: every source file
def sources():
    for top in ("source", "tools", "tests"):
        for here, _, files in os.walk(os.path.join(root, top)):
            for f in files:
                if f.endswith((".cpp", ".c", ".hpp", ".h")):
                    yield os.path.join(here, f)


def calls(listed, callees):
    want = {}
    for entry in lists[listed]:
        path, name, count = entry.split()
        want[(path, name)] = int(count)
    found = {}
    for path in sources():
        rel = os.path.relpath(path, root).replace(os.sep, "/")
        if rel.endswith(".h") or rel.endswith(".hpp"):
            continue
        for name, body in functions(path):
            if name in callees:
                continue  # the function itself
            n = sum(len(re.findall(r"\b%s\(" % c, body)) for c in callees)
            if n:
                found[(rel, name)] = found.get((rel, name), 0) + n
    for key in sorted(set(want) | set(found)):
        if want.get(key, 0) != found.get(key, 0):
            wrong.append("%s, in %s: %d calls of %s where tools/machine-changes.txt says %d"
                         % (key[1], key[0], found.get(key, 0), " or ".join(callees), want.get(key, 0)))


calls("calls ce_session_load_state or ce_session_state_load_file", RECORDING_LOADS)
calls("calls ce_session_load_movie_state or ce_session_movie_state_load_file", MOVIE_LOADS)

cast = re.compile(r"(reinterpret_cast\s*<\s*(?!const\b)[\w\s:]+\*\s*>|\(\s*(?!const\b)[\w:]+\s*\*\s*\))\s*\(?\s*ce_session_domain_ptr")
for path in sources():
    for n, line in enumerate(open(path, encoding="utf-8", errors="replace"), 1):
        if cast.search(line):
            wrong.append("%s:%d writes through a domain's pointer: ce_session_domain_write records the change"
                         % (os.path.relpath(path, root), n))

for w in wrong:
    print(w)
if wrong:
    sys.exit(1)
print("every change to the machine outside its movie is recorded: %d functions that take a session it may change listed, "
      "%d of them make one" % (len(declared), len(CHANGES)))
