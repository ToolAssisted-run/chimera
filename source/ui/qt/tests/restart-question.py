#!/usr/bin/env python3
# A restart of the machine with changes not saved asks first, as closing the
# project does: Save, Don't Save or Cancel (user-decided, 2026-12-02). A
# restart that then failed, or that waited for a file and was cancelled,
# closed the project without asking.
#
# Asked in the window: System > Reboot Core, its hotkey, the core log's
# reboot, and Project Settings' Restart with these. A run nobody watches
# (--headless) ends at any question, saying it, so the hotkey pressed by a
# script there shows the question is asked; a script's own reboot
# (client.reboot_core) is not asked about, and neither is a restart with
# nothing to save, or one with Customize's "never ask to save" on. The
# answers need something to click them: they were tried in the window, drawn
# off screen, while this was made (docs/design-principles.md). The ways in a
# script cannot press are read from the window's QML.
#   restart-question.py <chimera> <work folder> <package> <game> <qml folder>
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


def run(name, lua):
    proj = project(name)
    path = os.path.join(work, name + ".lua")
    with open(path, "w") as f:
        f.write(lua)
    try:
        return subprocess.run([chimera, "--headless", "--project", proj, "--core", package, "--lua", path],
                              env=env, timeout=120, capture_output=True, text=True)
    except subprocess.TimeoutExpired:
        return None


def said(r):
    return "the run was still going after 120 seconds" if r is None else (r.stdout + r.stderr)[-500:]


# A restart from the window starts the scripts again (a script's own
# client.reboot_core goes on instead): the script leaves a mark before it
# asks, and, started again, says what it finds and ends the run
def lua(name, before, how):
    mark = os.path.join(work, name + ".mark")
    return """
local mark = [[%s]]
local f = io.open(mark)
if f then
  f:close()
  print("restarted at frame " .. emu.framecount() .. " with " .. movie.length() .. " frames")
  client.exit()
  return
end
%s
io.open(mark, "w"):close()
local opened = chimera.session.opens
%s
local t = os.time()
while chimera.session.opens == opened and os.time() < t + 30 do emu.yield() end
print("restarted at frame " .. emu.framecount() .. " with " .. movie.length() .. " frames")
client.exit()
""" % (mark, before, how)


RECORD = """
tastudio.setrecording(true)
for i = 1, 20 do joypad.set({["P1 A"] = true}); emu.frameadvance() end
"""
HOTKEY = 'chimera.hotkeys.run("Reboot Core")'


def restarted(r):
    """the frame the machine had reached when the script started again, and the movie's length; None when it did not"""
    m = re.search(r"restarted at frame (\d+) with (\d+) frames", r.stdout if r is not None else "")
    return (int(m.group(1)), int(m.group(2))) if m else None


# Reboot Core's hotkey with changes not saved: the question, titled Reboot Core
r = run("asked", lua("asked", RECORD, HOTKEY))
check(r is not None and r.returncode == 64 and "[headless] caption: Reboot Core" in r.stderr
      and "Save Chimera Project?" in r.stderr and "restarted " not in r.stdout,
      "Reboot Core with changes not saved asks Save Chimera Project? first, and does not restart", said(r))

# nothing to save (a machine played past the movie's end grows it, which is a change): no question
r = run("saved", lua("saved", "", HOTKEY))
check(r is not None and r.returncode == 0 and restarted(r) is not None and restarted(r)[0] < 10,
      "with nothing to save, Reboot Core restarts without asking", said(r))

# Customize's "never ask to save": no question, the changes kept, still not saved
r = run("never", lua("never", "chimera.customize.neverAskSave = true\n" + RECORD, HOTKEY))
check(r is not None and r.returncode == 0 and restarted(r) is not None and restarted(r)[0] < 20 and restarted(r)[1] >= 20
      and "closing unattended with unsaved changes" in r.stderr,
      "with never ask to save on, Reboot Core restarts without asking, the changes kept", said(r))

# a script's own reboot is not asked about, and the script goes on
r = run("script", lua("script", RECORD, "client.reboot_core()"))
check(r is not None and r.returncode == 0 and restarted(r) is not None and restarted(r)[0] < 20 and restarted(r)[1] >= 20,
      "client.reboot_core is not asked about", said(r))


# the ways in a script cannot press, as the window's QML has them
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
