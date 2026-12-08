"""Writes a copy of a core package whose core is linked low (the synthetic
core's synth-low.wbx, at 0x10000000): a core whose memory must be at a fixed
address, for the tests of keeping it (docs/fixed-addresses.md). With no
package or no such core it writes an empty file, and the test that needs it
skips."""
import json
import os
import sys
import zipfile

src, wbx, out = sys.argv[1:4]
if not os.path.exists(src) or not os.path.exists(wbx):
    open(out, "wb").close()
    sys.exit(0)
with zipfile.ZipFile(src) as zi, zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as zo:
    for info in zi.infolist():
        data = zi.read(info.filename)
        if info.filename == "core.wbx":
            data = open(wbx, "rb").read()
        elif info.filename == "waterbox.config":
            cfg = json.loads(data)
            cfg["coreName"] = "Synth Low"
            cfg["runsOn"] = [r for r in cfg.get("runsOn", []) if r.endswith("x86_64")]
            data = (json.dumps(cfg, indent=2) + "\n").encode()
        zo.writestr(info, data)
