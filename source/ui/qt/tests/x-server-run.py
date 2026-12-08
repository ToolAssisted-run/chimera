#!/usr/bin/env python3
"""Runs a window test on an X server of its own, Xvfb's, where windows and
the keyboard move between them as on a desktop. Qt's offscreen platform
does not: there a menu closing left the keyboard where a dialog had put it,
while on a desktop the menu took it back (issue 747). The test is skipped
(exit 77) where Xvfb is not installed.

  x-server-run.py <test> [arguments...]
"""
import os
import shutil
import subprocess
import sys

xvfb = shutil.which("Xvfb")
if xvfb is None:
    print("SKIP: Xvfb is not installed")
    sys.exit(77)
# Xvfb picks a free display and writes its number on the pipe once it is ready
read, write = os.pipe()
server = subprocess.Popen([xvfb, "-displayfd", str(write), "-screen", "0", "1600x1000x24", "-nolisten", "tcp"],
                          pass_fds=[write], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
os.close(write)
with os.fdopen(read, "rb") as pipe:
    display = pipe.readline().strip().decode()
if display == "":
    server.kill()
    sys.exit("Xvfb did not start")
env = dict(os.environ, DISPLAY=":" + display, QT_QPA_PLATFORM="xcb", QT_QUICK_BACKEND="software")
try:
    code = subprocess.run(sys.argv[1:], env=env, timeout=50).returncode
except subprocess.TimeoutExpired:
    code = "the test was still running after 50 seconds"
finally:
    server.terminate()
    server.wait()
sys.exit(code)
