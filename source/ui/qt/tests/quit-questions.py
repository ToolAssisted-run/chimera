#!/usr/bin/env python3
# Quitting the program asks what closing each tool window asks, after the
# project's own question: RAM Watch's list, the Lua Console's saved session
# and Macro Input's macros (user-decided, 2026-12-15). Customize's box, When
# Chimera is closing, skip "unsaved changes" prompts and discard all, skips
# them all. Before, only the project was asked about, and a tool window's
# question could stop the quit half way, after the main window had gone.
#
# A run nobody watches (--headless) ends at any question, saying it (exit 64),
# so File > Exit's hotkey pressed by a script there shows which question is
# asked first. The answers need a person; the window test `quit questions`
# clicks them. The ways out a script cannot press are read from the QML.
#   quit-questions.py <chimera> <work folder> <package> <game> <qml folder>
import os
import re
import shutil
import subprocess
import sys

chimera, work, package, game, qml = sys.argv[1:6]
here = os.path.dirname(os.path.abspath(__file__))
shutil.rmtree(work, ignore_errors=True)
os.makedirs(work)
env = dict(os.environ, ALSOFT_DRIVERS="null", CHIMERA_QT_CONFIG=os.path.join(work, "settings.json"),
           CHIMERA_QT_CACHE=os.path.join(work, "cache"), CHIMERA_QT_RECOVERY=os.path.join(work, "recovery"),
           CHIMERA_QT_HASHES=os.path.join(work, "file-hashes.txt"))
for name in ("DISPLAY", "WAYLAND_DISPLAY", "QT_QPA_PLATFORM", "QT_QUICK_BACKEND"):
    env.pop(name, None)
failures = 0


def check(ok, what, got=None):
    global failures
    print(("PASS  " if ok else "FAIL  ") + what + ("" if ok or got is None else "  (" + got + ")"))
    if not ok:
        failures += 1


def project(name):
    folder = os.path.join(work, name)
    os.makedirs(folder)
    rom = os.path.join(folder, os.path.basename(game))
    shutil.copyfile(game, rom)
    out = os.path.join(folder, name + ".chimeraProject")
    subprocess.run([sys.executable, os.path.join(here, "game-project.py"), package, rom, out], check=True)
    return out


# the script makes its changes, presses File > Exit's hotkey, and, when the
# program is still running ten seconds later, says so and ends the run
def run(name, changes):
    proj = project(name)
    path = os.path.join(work, name + ".lua")
    with open(path, "w") as f:
        f.write(changes.replace("@", os.path.join(work, name).replace("\\", "/")) + """
print("pressing Exit")
chimera.hotkeys.run("Exit Program")
local t = os.time()
while os.time() < t + 10 do emu.yield() end
print("still running after Exit")
client.exit(3)
""")
    try:
        return subprocess.run([chimera, "--headless", "--project", proj, "--core", package, "--lua", path],
                              env=env, timeout=60, capture_output=True, text=True)
    except subprocess.TimeoutExpired as e:
        print("the run was still going after 60 seconds; it had said:")
        for out in (e.stdout, e.stderr):
            print(out.decode(errors="replace")[-1500:] if isinstance(out, bytes) else (out or "")[-1500:])
        return None


def said(r):
    return "the run was still going after 60 seconds" if r is None else (r.stdout + r.stderr)[-600:]


def asked(r, caption, text):
    return (r is not None and r.returncode == 64 and "pressing Exit" in r.stdout
            and "[headless] caption: " + caption in r.stderr and "[headless] text: " + text in r.stderr)


def quit_without_asking(r):
    return r is not None and r.returncode == 0 and "pressing Exit" in r.stdout and "[headless]" not in r.stderr \
        and "still running after Exit" not in r.stdout


# the changes each tool window asks about; the project is saved first where
# the movie grew, so that only the tool window is left to ask
RECORD = """
tastudio.setrecording(true)
for i = 1, 5 do joypad.set({["P1 A"] = true}); emu.frameadvance() end
local w = os.time()
while (chimera.pianoRoll.frameCount < 5 or not chimera.session.unsaved) and os.time() < w + 20 do emu.yield() end
"""
SAVED = """
client.pause()
tastudio.setrecording(false)
local p = os.time()
while not client.ispaused() and os.time() < p + 10 do emu.yield() end
for _ = 1, 5 do emu.yield() end
chimera.session.saveProject()
local s = os.time()
while chimera.session.unsaved and os.time() < s + 20 do emu.yield() end
print("the project saved: " .. tostring(not chimera.session.unsaved))
"""
WATCH = 'chimera.ramWatch.addSeparator("not saved")\n'
SESSION = 'chimera.luaConsole.saveSessionAs("@.luases")\nchimera.luaConsole.insertSeparator()\n'
MACRO = RECORD + SAVED + 'chimera.macroTool.setZone(0, 2)\n'
NEVER = "chimera.customize.neverAskSave = true\n"

r = run("nothing", "")
check(quit_without_asking(r), "with nothing changed, Exit quits without asking", said(r))

r = run("watch", WATCH)
check(asked(r, "RAM Watch", "Save watch file?"), "a RAM Watch list not saved: Exit asks Save watch file?", said(r))

r = run("session", SESSION)
check(asked(r, "Lua Console", "Save Lua Console session?"), "a Lua Console session with changes: Exit asks to save it", said(r))

r = run("macro", MACRO)
check(asked(r, "Macro Input", "You have unsaved macro(s). Do you wish to save them?"),
      "a macro not saved: Exit asks Macro Input's question", said(r))

# the project is asked about before any tool window
r = run("project", RECORD + WATCH)
check(asked(r, "Closing with Unsaved Changes", "Save Chimera Project?"),
      "a project with changes and a RAM Watch list not saved: the project is asked about first", said(r))

# Customize's box skips every one of them
r = run("never", NEVER + RECORD + WATCH + SESSION + 'chimera.macroTool.setZone(0, 2)\n')
check(quit_without_asking(r), "with Customize's box ticked, Exit quits without asking about any of them", said(r))


# the ways out a script cannot press, as the window's QML has them
def read(name):
    with open(os.path.join(qml, name), encoding="utf-8") as f:
        return f.read()


main, quit = read("Main.qml"), read("QuitQuestions.qml")
# every quit goes through the questions: Qt.quit() is called in one place,
# after them; a script's client.exit leaves unattended (2026-10-27) with Qt.exit
check("Qt.quit(" not in main, "Main.qml calls Qt.quit() nowhere itself", str(main.count("Qt.quit(")))
check(quit.count("Qt.quit(") == 1 and re.search(r"function now\(\) \{[^}]*Qt\.quit\(\)", quit) is not None,
      "QuitQuestions.qml quits in one place, after the questions")
check(re.search(r"function quitProgram\(\) \{ quitQuestions\.ask\(\) \}", main) is not None,
      "File > Exit asks every question first")
check(re.search(r"\n    onClosing: \(close\) => quitQuestions\.mainClosing\(close\)", main) is not None,
      "closing the main window asks first, and quits through the questions")
check(re.search(r"tools: \[ramWatchWindow, luaConsoleWindow, macroToolWindow\]", main) is not None,
      "RAM Watch, the Lua Console and Macro Input are asked about, in that order")
check(re.search(r"skip: root\.customize\.neverAskSave", main) is not None, "Customize's box skips the tool windows' questions")
for w in ("ramWatchWindow", "luaConsoleWindow", "macroToolWindow"):
    check(re.search(r"id: " + w + r";[^\n]*quitting: root\.leaving", main) is not None,
          w + " closes with the program without asking again")
# the core stopped: its ways out ask about the tool windows, not the project again
check("quitQuestions.askToolsThenQuit()" in main, "the core stopped, Save and close asks about the tool windows")
check(re.search(r"id: closeKeepingWorkDialog[\s\S]*?onAccepted: quitQuestions\.askTools\(", main) is not None,
      "the core stopped, Close without saving asks about the tool windows first")
# the restart that keeps a core's memory: every question first, the new
# Chimera started after them, and this one quits only when it started
check(re.search(r"id: restartKeepingMemoryDialog[\s\S]*?quitQuestions\.ask\(\(\) => \{\s*if \(root\.session\.run\(\"restartKeepingMemory\"\)\) \{ quitQuestions\.now\(\); return \}",
                main) is not None, "the restart keeping memory asks every question before it starts the new Chimera")
check(main.count('"restartKeepingMemory"') == 1, "the new Chimera is started in one place")

print("%d failed" % failures)
sys.exit(1 if failures else 0)
