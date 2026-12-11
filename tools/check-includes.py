#!/usr/bin/env python3
"""Every #include that climbs folders ("../") names a file that is there,
counted from the folder of the file that includes it (issue 793).

The compiler looks for such a path from the including file's folder first,
then from each include folder of the build. "../../extern/cjson/cJSON.h" in
source/engine/source/ is not there from its own folder, but it was found
from the build folder when that was build/<name>, two levels down: a build
folder anywhere else (outside the tree, or deeper in it) did not compile.
A library is included by name through an include folder the build gives
("cJSON.h"), or by a path that is right from the file itself.

Reads source/, tests/ and tools/ (not extern/, the libraries Chimera carries,
nor build/).

Usage: check-includes.py <repository root>. Prints each include that is not
there and exits 1, or prints one line and exits 0.
"""
import os
import re
import sys

root = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else ".")
include = re.compile(r'^\s*#\s*include\s*[<"]((?:\.\./)+[^>"]+)[>"]')
suffixes = (".c", ".cc", ".cpp", ".h", ".hh", ".hpp", ".inl", ".m", ".mm")

bad = []
checked = 0
for top in ("source", "tests", "tools"):
    for folder, dirs, files in os.walk(os.path.join(root, top)):
        dirs[:] = sorted(d for d in dirs if not d.startswith("."))
        for name in sorted(files):
            if not name.endswith(suffixes):
                continue
            path = os.path.join(folder, name)
            with open(path, encoding="utf-8", errors="replace") as f:
                for number, line in enumerate(f, 1):
                    m = include.match(line)
                    if not m:
                        continue
                    checked += 1
                    target = os.path.normpath(os.path.join(folder, m.group(1)))
                    if not os.path.exists(target):
                        bad.append(f"{os.path.relpath(path, root)}:{number}: "
                                   f"{m.group(1)} is not there from this file's folder")

for b in bad:
    print(b)
if bad:
    sys.exit(1)
print(f"{checked} includes that climb folders, each there from its own file")
