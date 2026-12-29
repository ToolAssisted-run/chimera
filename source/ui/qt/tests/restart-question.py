#!/usr/bin/env python3
# A restart of the machine with changes not saved asks first, as closing the
# project does: Save, Don't Save or Cancel (user-decided, 2026-12-02). This
# checks the QML wiring for every restart entry point in the window: System >
# Reboot Core, its hotkey, the core log's reboot dialog, and Project Settings'
# Restart with these.
#   restart-question.py <qml folder>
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


main, settings, core_log = read("Main.qml"), read("ProjectSettings.qml"), read("CoreLog.qml")
action = re.search(r'Action \{[^\n]*hotkey: "Reboot Core"[^\n]*\}', main)
check(action is not None and "onTriggered: root.rebootCore()" in action.group(0),
      "System > Reboot Core asks first", action.group(0) if action else "no Reboot Core action")
check(re.search(r'"Reboot Core": rebootCoreAction', main) is not None, "Reboot Core's hotkey is the menu's action")
# the core log's questions are CoreLog.qml's (issue 722): its Yes to the restart is the main window's
log = re.search(r"id: rebootDialog.*?onAccepted: ([^\n]*)", core_log, re.S)
asked = re.search(r"CoreLog \{[^}]*onRebootAsked: ([^\n]*)", main)
check(log is not None and log.group(1).strip() == "coreLog.rebootAsked()" and asked is not None
      and asked.group(1).strip() == "root.rebootCore()", "the core log's reboot asks first",
      (log.group(1) if log else "no core log reboot") + " / " + (asked.group(1) if asked else "no CoreLog in the main window"))
check(re.search(r"askFirst: \(then\) => root\.restartAsking\(then, projectSettingsWindow", main) is not None
      and re.search(r"onAccepted: win\.askFirst\(\(\) => \{ win\.vm\.run\(\"restartWith\"\)", settings) is not None,
      "Project Settings' Restart with these asks first, over its own window")
# and before that, a question to approve the restart, saying what it loses
# (user-decided, 2026-12-15): its Yes is the only way to the restart
question = re.search(r"MessageBox \{\s*id: restartQuestion(.*?)\n    \}", settings, re.S)
check(re.search(r"onClicked: restartQuestion\.open\(\)", settings) is not None and question is not None
      and 'text: qsTrId("project_settings.restart_the_machine_with_the_new")' in question.group(1)
      and "Dialog.Yes" in question.group(1) and "onAccepted: win.askFirst(" in question.group(1)
      and settings.count('run("restartWith")') == 1,
      "Project Settings' Restart with these asks to approve the restart first, and only its Yes restarts")

print("%s: %d failed" % ("FAIL" if failures else "PASS", failures))
sys.exit(1 if failures else 0)
