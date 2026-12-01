---
name: Bug report
about: Something is wrong - a crash, a wrong picture, an input lost, a movie that does not replay
title: "[<core or area>] <what happens, in one line>"
labels: bug
---

<!-- Fill what applies; the more of it there is, the fewer round trips. -->

<!-- Help > Report an Issue in Chimera fills in the next seven fields: copy its text and paste over them.
     Its "Save as Zip..." button saves the files asked for under Attach as one zip.
     Help > Copy Version Info gives the build, the core, its system and its renderer. -->
**Chimera build:** <!-- the exact string from Help > About or the release name, e.g. Nightly 2026-09-19 (cd4b89cd) -->

**Core and version:** <!-- as the Core Manager shows it, e.g. RPCS3 2026-09-19 (4e678a9). Frontend and core should be from the same day or later: a build from before a core's format changes cannot read what that core writes. -->

**System:** <!-- the system the core was running, as Chimera names it, e.g. Game Boy Advance (GBA): a core may run several -->

**OS and GPU:** <!-- e.g. Windows 11, RTX 4060 Ti -->

**CPU and memory:** <!-- e.g. AMD Ryzen 7 5800X (16 threads), 32 GB -->

**Game:** <!-- the file name(s) exactly as they appear in the project, and which slot each went in -->

**Renderer and non-default settings:** <!-- the renderer setting even when it is the default (software / opengl / opengl-hw / vulkan-hw), and any project setting you changed -->

**Steps, from New Project:**
1.
2.
3.

**Expected:**

**Happened:**

**Does this issue happen in the upstream core? (Yes, No, N/A):** <!-- the emulator the core is made from, run on its own (Supermodel, PCSX2, RPCS3...). If it does, it is not an issue to submit here: Chimera does not fix upstream issues, so report it to that project. N/A when there is no upstream program to try. -->

**Attach:**
- [ ] the `.chimeraProject` (it names every file by hash, and carries the inputs)
- [ ] a screenshot
- [ ] for a crash: the three files Chimera writes - `<date> pid<N>.txt` and `.dmp` from the data directory's `Crashes` folder (Config > Data Directory... opens it), and `minibox-diag.log` from next to `Chimera.exe`
- [ ] the core's log: **Help > Export Core Log...**, choose where to save it and let the core reboot, do what shows the problem, then **Help > Export Core Log...** again to turn it off, and attach the file

- [ ] I tried the newest nightly
