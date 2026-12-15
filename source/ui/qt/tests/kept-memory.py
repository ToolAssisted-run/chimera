#!/usr/bin/env python3
# A core whose memory must be at a fixed address (the synthetic core linked
# at 0x10000000), that memory held by something else in the process
# (CHIMERA_HOLD_RANGE_FOR_TEST, a test's stand-in for a heap or a driver's
# mapping): docs/fixed-addresses.md, user-decided 2026-12-08.
#
#   chimera-run, held: the open fails and says what holds the memory
#   chimera-run --restart-if-taken, held: it starts again with the memory
#     kept from the new process's first moment (the new process cannot be
#     given it by what holds it in the first one), and the movie plays to the
#     same memory as with nothing held
#   chimera-run --keep-range, held: kept first, the hold finds it taken
#   the window, held (--headless): it asks whether to start again, saying
#     what holds the memory; and the window's answer is wired to the view
#     model's restart (read from its QML: nobody clicks in a test)
#
#   kept-memory.py <chimera-run> <chimera> <work folder> <package> <game> <movie> <qml folder>
import os
import re
import shutil
import subprocess
import sys

crun, chimera, work, package, game, movie, qml = sys.argv[1:8]
if os.path.getsize(package) == 0:
    print("SKIP: no package of a core linked low (tests/synth/build-package.sh)")
    sys.exit(0)
shutil.rmtree(work, ignore_errors=True)
os.makedirs(work)
HOLD = "0x10100000-0x10110000"
env = dict(os.environ, ALSOFT_DRIVERS="null")
for name in ("CHIMERA_HOLD_RANGE_FOR_TEST", "CHIMERA_KEEP_RANGE", "DISPLAY", "WAYLAND_DISPLAY", "QT_QPA_PLATFORM", "QT_QUICK_BACKEND"):
    env.pop(name, None)
held = dict(env, CHIMERA_HOLD_RANGE_FOR_TEST=HOLD)
failures = 0


def check(ok, what, got=None):
    global failures
    print(("PASS  " if ok else "FAIL  ") + what + ("" if ok or got is None else "  (" + got + ")"))
    if not ok:
        failures += 1


rom = os.path.join(work, os.path.basename(game))
shutil.copyfile(game, rom)
project = os.path.join(work, "low.chimeraProject")
made = subprocess.run([crun, "--new-project", project, package, rom, movie], env=env, capture_output=True, text=True, timeout=120)
check(made.returncode == 0, "a project of the core linked low", made.stderr[-300:])


def run(tag, environment, *extra):
    ram = os.path.join(work, tag + ".ram")
    r = subprocess.run([crun] + list(extra) + ["--project", project, package, "--dump", "RAM=" + ram],
                       env=environment, capture_output=True, text=True, timeout=240)
    out = r.stdout + r.stderr
    return r.returncode, out, open(ram, "rb").read() if os.path.exists(ram) else None


code, out, plain = run("plain", env)
check(code == 0 and plain, "nothing held: the movie plays", out[-300:])

code, out, ram = run("held", held)
check(code != 0 and ram is None, "held: the core is not opened", "exit %d" % code)
check("0x10000000" in out and "0x10100000" in out and "something else" in out,
      "held: what holds the memory is said", out[-400:])

code, out, ram = run("restart", held, "--restart-if-taken")
check("starting again with 0x10000000-" in out, "held, --restart-if-taken: it starts again keeping the memory", out[-400:])
check(re.search(r"chimera: 0x10000000-0x[0-9a-f]+ kept for a core's memory", out) is not None,
      "the new process keeps it from its first moment", out[-400:])
check(re.search(r"CHIMERA_HOLD_RANGE_FOR_TEST 0x10100000-0x10110000 not held", out) is not None,
      "and what held it in the first process cannot hold it in the new one", out[-400:])
check(code == 0 and ram == plain, "the movie plays there to the same memory as with nothing held",
      "exit %d, %s" % (code, "same" if ram == plain else "no dump" if ram is None else "differs"))

code, out, ram = run("kept", held, "--keep-range", "0x10000000-0x20000000")
check(code == 0 and ram == plain and "kept for a core's memory" in out,
      "--keep-range given, held after: the movie plays to the same memory", out[-300:])

# the window, nobody watching: it asks whether to start again, and says why
wenv = dict(held, CHIMERA_QT_CONFIG=os.path.join(work, "settings.json"), CHIMERA_QT_CACHE=os.path.join(work, "cache"),
            CHIMERA_QT_RECOVERY=os.path.join(work, "recovery"), CHIMERA_QT_HASHES=os.path.join(work, "file-hashes.txt"))
try:
    w = subprocess.run([chimera, "--headless", "--project", project, "--core", package], env=wenv, timeout=120,
                       capture_output=True, text=True)
    asked = "[headless] caption: Start Chimera again?" in w.stderr
    check(asked and "0x10100000" in w.stderr, "the window asks whether to start again, saying what holds the memory",
          w.stderr[-400:])
except subprocess.TimeoutExpired:
    check(False, "the window asks whether to start again", "it did not end")

main = open(os.path.join(qml, "Main.qml"), encoding="utf-8").read()
dialog = re.search(r'id: restartKeepingMemoryDialog.*?\n    }\n', main, re.S)
# the questions asked before quitting come first, and the new Chimera is
# started only after them (user-decided, 2026-12-15)
check(dialog is not None and 'quitQuestions.ask(() => {' in dialog.group(0)
      and 'if (root.session.run("restartKeepingMemory")) { quitQuestions.now(); return }' in dialog.group(0)
      and 'root.session.run("declineRestart")' in dialog.group(0),
      "the window's answer asks the quit's questions, then starts again and quits, or declines")
check(re.search(r"if \(root\.session\.restartOffered\) \{\s*restartKeepingMemoryDialog\.text", main) is not None,
      "a failed open whose memory was held asks, and others say why as before")
print("%s: %d failed" % ("FAIL" if failures else "PASS", failures))
sys.exit(1 if failures else 0)
