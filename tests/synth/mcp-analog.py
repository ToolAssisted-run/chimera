#!/usr/bin/env python3
"""Analog controls through the MCP server (issue 731): the values an agent
gives sticks, triggers and mouse axes reach the movie and the machine.

Usage: mcp-analog.py <chimera-mcp> <gridWalker.testrom> --cores <dir> --work <dir> --files <dir>

chimera-mcp opens a machine of its own (no window) from "Synth Analog", a
copy of the synthetic core's package that declares four analog controls and
turns on the axesProperty setting: the core then names its "Axes", the
values it was last given, as a game property. The script writes each frame's
controls by name with set_input's 'inputs', reads the lines back with
get_input, plays the frames one by one and reads what the core was given on
each; it does the same with try_input and set_buttons, and checks that a
value outside an axis's range is refused.

Prints one line for each thing that is wrong and exits 1, or exits 0.
"""
import json
import subprocess
import sys

mcp, rom = sys.argv[1:3]
wrong = []


def check(what, ok):
    if not ok:
        wrong.append(what)


agent = subprocess.Popen([mcp] + sys.argv[3:], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
next_id = 0


def rpc(method, params=None):
    global next_id
    next_id += 1
    agent.stdin.write(json.dumps({"jsonrpc": "2.0", "id": next_id, "method": method, "params": params or {}}) + "\n")
    agent.stdin.flush()
    return json.loads(agent.stdout.readline())


def call(tool, **arguments):
    result = rpc("tools/call", {"name": tool, "arguments": arguments})["result"]
    return result["isError"], "\n".join(c["text"] for c in result["content"] if c["type"] == "text")


def facts(tool, **arguments):
    error, text = call(tool, **arguments)
    check("%s %s is answered: %s" % (tool, arguments, text[:160]), not error)
    return {} if error else json.loads(text.split("\n")[0])


rpc("initialize", {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "the witness", "version": "1"}})
agent.stdin.write(json.dumps({"jsonrpc": "2.0", "method": "notifications/initialized"}) + "\n")
agent.stdin.flush()

AXES = ["P1 Stick X", "P1 Stick Y", "P1 Trigger", "P1 Mouse X"]
opened = facts("open_game", core="Synth Analog", files={"rom": [rom]})
check("the core with analog controls opens", opened.get("core") == "Synth Analog")
axes = {a["name"]: a for a in facts("controls").get("axes", [])}
check("controls gives each axis's rest value and range: %s" % axes,
      [axes.get(n, {}).get("min") for n in AXES] == [-128, -128, 0, -1000]
      and [axes.get(n, {}).get("max") for n in AXES] == [127, 127, 255, 1000]
      and all(axes.get(n, {}).get("rest") == 0 for n in AXES))


def given():
    """What the core was given for each axis on the frame it last ran (its Axes property, an element an axis)."""
    return [int(facts("get_property", name="Axes[%d]" % i).get("value", "0")) for i in range(4)]


frames = [
    {"axes": {"P1 Stick X": -128, "P1 Stick Y": 127, "P1 Trigger": 200}},
    {"buttons": ["P1 A"], "axes": {"P1 Mouse X": -1000}},
    {},
    {"buttons": ["P1 Right"], "axes": {"P1 Stick X": 64, "P1 Mouse X": 999}},
]
expected = [[f.get("axes", {}).get(n, 0) for n in AXES] for f in frames]
written = facts("set_input", frame=0, inputs=frames)
check("set_input writes each frame's analog values by name", written.get("count") == 4 and written.get("movie_length") == 4)
lines = facts("get_input", count=10).get("entries", [])


def axis_fields(line):
    """The analog values in a movie line, in the machine's order (each is written five wide, then a comma)."""
    return [int(field) for field in line.replace("|", ",").split(",") if field.strip().lstrip("-").isdigit()]


check("the movie holds them, every axis not named at rest: %s" % lines, [axis_fields(l) for l in lines] == expected)
check("and the buttons named, the rest released", ["A" in l for l in lines] == [False, True, False, False]
      and ["R" in l for l in lines] == [False, False, False, True])
reached = []
for f in range(4):
    facts("seek", frame=f + 1)
    reached.append(given())
check("each frame the machine runs, the core is given that frame's values: %s" % reached, reached == expected)

# try_input: the same frames played aside, the values read after each
facts("seek", frame=0)
tried = facts("try_input", frames=4, inputs=frames, read=[{"property": "Axes[%d]" % i} for i in range(4)], each_frame=True)
seen = [[int(v.get("value", "0")) for v in row.get("values", [])] for row in tried.get("each_frame", [])]
check("try_input gives the core each frame's values too: %s" % seen, seen == expected)
check("and leaves the movie as it was", facts("get_input", count=10).get("entries") == lines)

# set_buttons: one axis over a range, the others kept
facts("set_buttons", frame=1, count=2, axes={"P1 Trigger": 255})
after = [axis_fields(l) for l in facts("get_input", count=10).get("entries", [])]
check("set_buttons sets an axis over frames and keeps the others: %s" % after,
      after == [expected[0], expected[1][:2] + [255] + expected[1][3:], expected[2][:2] + [255] + expected[2][3:], expected[3]])
facts("undo")

# values outside an axis's range are refused, saying the range, and change nothing
for tool, arguments, what in (
        ("set_input", {"frame": 0, "inputs": [{"axes": {"P1 Stick X": 128}}]}, "-128 to 127"),
        ("set_buttons", {"frame": 0, "axes": {"P1 Trigger": -1}}, "0 to 255"),
        ("try_input", {"frames": 1, "axes": {"P1 Mouse X": 5000}}, "-1000 to 1000"),
        ("try_input", {"frames": 1, "inputs": [{"axes": {"P1 Stick Y": 1.5}}]}, "whole number")):
    error, text = call(tool, **arguments)
    check("%s refuses %s, saying '%s': %s" % (tool, arguments, what, text[:120]), error and what in text)
check("the refused values changed nothing", facts("get_input", count=10).get("entries") == lines)

facts("close")
agent.stdin.close()
agent.wait()
for line in wrong:
    print("WRONG: " + line)
sys.exit(1 if wrong else 0)
