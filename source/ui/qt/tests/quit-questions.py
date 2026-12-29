#!/usr/bin/env python3
# Quitting the program asks what closing each tool window asks, after the
# project's own question: RAM Watch's list, the Lua Console's saved session
# and Macro Input's macros (user-decided, 2026-12-15). Customize's box skips
# them all. The runtime dialog flows are tested by test_quit_questions; this
# script checks the QML wiring for every quit path in the window.
#   quit-questions.py <qml folder>
import os
import re
import sys

qml = sys.argv[1]
failures = 0


def check(ok, what, got=None):
    global failures
    print(("PASS  " if ok else "FAIL  ") + what + ("" if ok or got is None else "  (" + got + ")"))
    if not ok:
        failures += 1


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
