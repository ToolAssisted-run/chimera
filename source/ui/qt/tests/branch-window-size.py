#!/usr/bin/env python3
# The window's size after a branch is loaded in a project opened again (issue
# 688). The window runs twice in one folder, its settings and caches kept
# between the runs: the first makes a branch and saves the project, the second
# opens that project and loads the branch from the state kept in the cache.
#   branch-window-size.py <work folder> <chimera> <project> <package> <script>
import os
import shutil
import subprocess
import sys

work, chimera, project, package, script = sys.argv[1:6]
shutil.rmtree(work, ignore_errors=True)
os.makedirs(work)
saved = os.path.join(work, "branch-window-size.chimeraProject")
env = dict(os.environ, QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", ALSOFT_DRIVERS="null",
           CHIMERA_QT_CONFIG=os.path.join(work, "settings.json"), CHIMERA_QT_CACHE=os.path.join(work, "cache"),
           CHIMERA_QT_RECOVERY=os.path.join(work, "recovery"), CHIMERA_QT_HASHES=os.path.join(work, "file-hashes.txt"),
           BRANCH_PROJECT=saved)
for step, opened in (("make", project), ("load", saved)):
    try:
        code = subprocess.run([chimera, opened, package, "--play", "--lua", script], env=dict(env, BRANCH_STEP=step),
                              timeout=60).returncode
    except subprocess.TimeoutExpired:
        sys.exit("the window was still running after 60 seconds (%s)" % step)
    if code != 0:
        sys.exit("the window quit with %d (%s)" % (code, step))
print("PASS  the picture's area is as large after the branch's load as before it")
