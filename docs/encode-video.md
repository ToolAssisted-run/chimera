# Encoding a video

A video is an encode of a run. In Chimera it is one act, in one window, and it
is over when the window closes.

## What it replaced

The BizHawk lineage made a video out of three commands that had nothing to do
with each other, in an order nobody told you:

1. `File > A/V Writer > Config and Record A/V...` - pick a writer, pick a codec,
   pick a file, and the recording starts *now*, wherever the emulator happens to
   be sitting.
2. Play the movie. However you like. At whatever speed. If you forgot, you
   recorded nothing; if you started late, you recorded part.
3. `File > A/V Writer > Stop A/V Writer`. If you forgot this one, the file was
   never closed and some of it was never written.

Every one of those steps could be done wrongly, and the result of doing them
wrongly was a file that looked plausible and was not what you asked for.

## What it is now

`File > Encode Video...` opens a window that asks for everything at once:

- **the file** to write
- **the ffmpeg command** that fills it, written by hand or put there by a
  **preset**; the container it names (`-f`) decides the file's extension
- **the two markers** to encode between, inclusive at both ends
- **the picture**: an output size (or the size the core draws), whether to pad
  or scale to it, whether to sync to audio, and whether the OSD and the Lua
  layer are in shot - the same settings the A/V writer has always read out of
  the config, written to the same place
- **the frame rate**: the game's own, or one set by hand ("Frame rate to",
  1 to 240 frames a second; issue 547). ffmpeg is given `-r` and repeats
  frames to keep to it, so a 35 frames-a-second game written at 60 keeps
  every frame where a 30 frames-a-second site would drop some

Start Encode winds the run to the first marker, reproduces it as fast as the
machine will go, writes each frame out, closes the file, and puts the emulator
back on the frame you were on. A video already at that name is not replaced
without asking: the window opens on the same suggested name every time, and
trying another size over the run you just made used to overwrite it with no
word said.

The suggested file is named for the open project (or, with no project, the
game) and goes in the A/V Dumps folder. A file you chose yourself is kept
while the same project is open. Open another project, or save this one under
a new name with Save As, and the window suggests a file named for that
project, whether it is opened afterwards or is already open (issue 816:
before, it kept the first project's name until Chimera was restarted). The
view model decides this (its `suggestForProject` command); the window only
asks it when it opens and when the project's file changes.

The window shows how far along it is, both its recent speed over the last
second and its overall average speed (`42 fps (avg 60 fps)`), and roughly how
much longer it will take based on the overall average. While encoding, `View >
Display FPS` in the main window also updates with the live encoding speed every
half second (user-decided, 2026-12-21, issue 864). Stop ends it early and leaves
a playable file of what got written. Closing the window stops it too: nothing
keeps running behind the dialog.

## When the picture changes size

Some machines change the size of their picture as they run. A PlayStation
game often does, between its menus, its videos and its game. A video file
holds pictures of one size, so with no output size set, Encode Video starts
a new file each time the picture's size changes: `name.mp4`, then
`name_1.mp4`, `name_2.mp4` and so on, each holding the frames of one size
in the order they came (issue 815). This is what Chimera has always done.

There are two ways to get one file instead:

- **Resize to** a size of your own. Every frame is made that size, padded
  with black bars or stretched, as the Pad box says.
- **One file at the largest size** (off at first, kept with the other
  settings of the window). Start Encode first plays the marked range once
  without writing anything, drawing each frame only to learn its size; the
  status line says "Step 1 of 2" while it does. It then writes one file at
  the largest width and the largest height it saw ("Step 2 of 2"). With Pad
  ticked, a smaller picture is put in the middle of that size with black
  borders round it, at its own size; without Pad it is stretched to fill it.
  Stop works in both steps; stopped in the first, nothing is written. The
  first step costs a second play of the range, at the machine's full speed.
  Scripts have their turns in both plays, as in any encode.

With Resize to ticked, the box is greyed and the window says that the video
is already one file at that size: the option changes nothing then.

A machine whose pixels change shape with the size (a picture 640x240 shown
as tall as one 640x480, its pixels twice as tall as wide) is written in the
shape it is shown in. If every picture in the range has pixels of the same
shape, the file keeps that shape, as a file of one size does. If they
differ, the file has square pixels, and a picture whose pixels are not
square is first stretched along one side, the side that keeps all its
pixels, to its shown shape: that 640x240 picture counts as 640x480 when the
largest size is found, and is written as 640x480. The largest size is
worked out from these shown sizes.

## Presets

The Preset box above the command offers ready-made commands by name (issue
323): the default (H.264 and AAC in an MP4), four for YouTube at 2160 lines -
landscape or portrait, scaled smoothly (lanczos, for pictures drawn as
photographs) or sharply (nearest neighbour, for pixel art), at a quality
YouTube keeps - and four in full colour in Matroska with FLAC sound: H.264
in YUV 4:4:4, which changes some colours by a level, and three that keep
every pixel and every sample (H.264 in RGB, H.265 in RGB and UT Video).
Picking one writes its command into the command box and nothing else; the
command box is still what the encode uses, and an edit to it makes the
Preset box say "Your own command". A command typed that is a preset's shows
that preset.

The last preset, "Lossless 16x for pixel games", is encoded by Chimera itself;
the section below says how.

Every file is written in the shape the machine shows its picture in, not the
shape of its pixels: a PC-98's 640x400 picture, shown 4:3, is written as
640x400 with pixels 5:6 wide to high, so it plays at 4:3 (issue 375). The
YouTube presets scale to that shape (`dar` in ffmpeg's scale filter) with
square pixels: that picture comes out 2880x2160. A size asked for in the
window is written with square pixels.

With Capture OSD ticked the video is the picture as the window shows it, at
the size of the window's picture area, with the counters, the messages and
what scripts draw, as the old window wrote it (owner, 2026-10-30): a 320x200
picture shown 320x240 in a window at 4x is written 1280x960, in square
pixels. Capture Lua alone writes the machine's own pixels with what scripts
draw over them. The window's "now" beside Current size says the size that
will be written, and Current size puts it in the size boxes.

The default MP4 stores colour at half the width and height of the picture
(YUV 4:2:0), as most players need, so a dither of two colours one pixel
apart becomes their average. The 4:4:4 and lossless presets keep it; the
default stays 4:2:0 because it plays everywhere (owner, 2026-10-28).

## Lossless 16x, encoded by Chimera

H.264 describes a picture in blocks of 16x16 pixels. With each pixel of the
machine made one such block, a block has a single colour: the same as in the
last frame, the same as a block of the last frame some whole pixels away
(scrolling), or a new colour. Chimera compares the machine's own small
pictures and writes the H.264 directly (`h264_blocks.cpp`), so the large
picture is never made.

- **The command** is `-c:v chimera_16x -c:a aac -b:a 384k -f mp4`.
  `chimera_16x` is not a name ffmpeg knows: Chimera encodes the video, tells
  ffmpeg `copy` in that word's place, and puts the H.264 in the NUT stream
  where the raw pictures would be. The sound and the container may be changed
  in the command (`-c:a flac -f matroska`), but filters (`-vf`) cannot be
  used, because ffmpeg does not decode the video.
- **What lossless means here.** Each colour is turned into 8-bit YUV once
  (BT.709, limited range) and rounded to the nearest level, as in every 4:2:0
  video. After that every block decodes to exactly that colour, and a dither
  stays a dither, since a block has one colour. The RGB presets are the ones
  that keep the exact RGB values.
- **The picture** may be up to 256x544 pixels (4096x8704 in the video), at up
  to 120 frames a second: H.264 level 6.0 to 6.2. A larger one is refused with
  a message that says its size. Resize to and One file at the largest size
  work, at the machine's scale.
- **The shape of a pixel** is written in the H.264 stream and in the file.
  No pixel is resized to make the shape: a NES's 256x240 is always 4096x3840,
  and a player that reads the shape shows it as wide as the machine does.
- **Capture Lua** works at the machine's own size. **Capture OSD** does not,
  as it is the window's picture, and neither does **Frame rate to**, which
  ffmpeg does by repeating pictures. Start Encode says so when either is
  ticked.
- **Playing it** needs a decoder that takes H.264 level 6. ffmpeg's does; not
  every graphics card's does.

`test-h264-blocks` writes noise, scrolling, still and mixed pictures of many
sizes, decodes them with the ffmpeg the build ships and compares every pixel.

## Markers, not frame numbers

The stretch is named by markers because a run already knows where it starts,
where its input stops and where it ends - Chimera gives every movie those three
permanently, and they follow every edit. The window opens on **Run start** to
**Run end**, which is the whole run, which is most encodes. **Last input** is
there for the common case of not wanting to publish a minute of an idle
character after the final press.

## Read only, always

An encode reproduces a movie; it does not author one. While one is running the
movie plays read only and no
greenzone state is kept and no lag is written down for the frames that go by.
A run of a hundred thousand frames costs no memory and leaves the project
exactly as it was found - looking at something should not change it.

An encode whose first frame is 0 does not load the state stored for frame 0: it
powers the machine on again, as Restart does (issue 639). Some cores have a
setting under which a saved state does not keep the picture, so after a load the
first frames would show the picture that was on screen before the encode. A
fresh power-on is exact for every core. An encode that starts later still loads
the nearest state and plays on, so a core whose states keep no picture (its
"fast" setting) can show an out-of-date picture for a frame or two at the start;
use the core's exact setting for such an encode. Powering on costs one boot of
the core, and the state history is written to a file and read back so that the
project is as it was: only RAM Search's candidate list is cleared. If the machine
cannot be powered on again, even on a second try, the encode says so, the inputs
are saved to the project's file and the project is closed. While one of the
core's own windows is open (issue 610) the machine cannot be closed, so an encode
from frame 0 then loads the frame 0 state as an encode from a later frame does.

Where the emulator was when the encode borrowed it is kept as a state file
in the project's cache folder (`encode-restore-<id>.state`), written and read
by the engine the way a branch's state is, and deleted when the emulator is
handed back. It used to be kept in memory, and a machine whose state is
bigger than 2 GB (a PlayStation 3's often is) could not start an encode at
all (chimera issue 282).

The frames that go into the file are the frames the emulator produced, not a
second rendering of them: the job does not emulate anything itself. It only
makes the main run loop run a frame every iteration, unthrottled, and decides
when to stop. `AvFrameAdvance` writes them out exactly as it always has.

## ffmpeg

ffmpeg ships in the bundle, in `dll/` (Linux), `bin\` (Windows) or
`Contents/MacOS/bin` (the Mac app), put there at build time by
`tools/build-ffmpeg.sh`. Chimera used to name a version, a URL and
a checksum and ask the person to go and fetch it the first time they wanted a
video; there is nothing to ask any more.

It is machine code, so each bundle has the ffmpeg of its CPU: a Linux
bundle's and a Mac's are built on the kind of machine they are for (x86-64
or arm64), and Windows' are cross-built on Linux for x64 (mingw-w64) and
arm64 (llvm-mingw; x265 without its assembly there). A Mac's links the
system's own libraries, as every Mac program does, and runs on macOS 14.4 or
later.

Since 2026-11-04 it is our own build (owner's choice, issue 492): FFmpeg 7.1.1
with only what Encode Video's formats use, linked statically with x264 and
x265. It reads the NUT stream Chimera writes, encodes with libx264,
libx264rgb, libx265, UT Video, FFV1, raw pictures, AAC, FLAC and 16-bit PCM
(and AC-3, Matroska's own sound when a format names none),
writes MP4, Matroska, AVI, NUT, raw and WAV files, and has the scale, setsar, crop,
pad and fps filters and the ones ffmpeg adds by itself to change a format. It
also reads back the files it writes (H.264, H.265, FFV1, UT Video, FLAC and
PCM in Matroska, MP4 or AVI), which is how the tests count the frames they encoded
and check that a lossless format kept every pixel. A format typed by hand that needs
anything else is refused by ffmpeg with its own message. Before, it was a
ready-made static build of everything (4.4.1): 77 MB on Linux and 26 MB of the
60 MB Windows download; now 14 MB and 13 MB.

Every source is pinned by its SHA256 (FFmpeg's release, Debian's copies of
x264 and x265; when those cannot be had, the same commits from GitHub -
FFmpeg's repository, a mirror of x264's, MulticoreWare's x265 - with the few
files that name the version put back as the releases have them, which builds
the same program but for its 20-byte build ID) and kept in `build/deps`, and the finished binary is kept there
under a name made from the script's own hash, so it is built once until the
script changes; CI caches it the same way. A build takes about a minute for
Linux and a minute and a half for Windows (mingw-w64) on eight cores, and
needs a C and C++ compiler, make, cmake, nasm and pkg-config.

It is a separate GPL program (version 2 or later, because of x264 and x265),
run over a pipe, and `ffmpeg-LICENSE.txt` beside it carries the GPL, each
source's address and hash, and FFmpeg's configuration.

On macOS it is the same build, made on the Mac (`tools/build-ffmpeg.sh macos
<dll folder>`), and `tools/build-app-macos.sh` puts it in the app.

## From a script

The same job, without the window:

```lua
local err = client.encodevideo("/tmp/run.mkv", 0, 1799, "-c:v ffv1 -c:a pcm_s16le -f matroska")
if err ~= nil then error(err) end
while client.encodingvideo() do emu.frameadvance() end
```

That is what `tests/synth/run-witness.sh` uses to prove the whole path on every
run: it encodes a stretch of a real project with the synthetic core and checks
that the file holds exactly the frames that were asked for, both ends included,
and that the emulator was handed back on the frame it was borrowed from. It
counts them with the ffmpeg the build ships, not a system ffprobe: a gate must
not depend on a tool the machine happens to have, and a CI runner has none.

While the encode is running, `client.encodingvideo()` returns `true` and
`client.ispaused()` returns `false`, and any Lua script waiting on
`emu.yield()` while paused gets a turn before the first frame is encoded so
scripts draw over every encoded frame including frame 0. Once the encode
finishes or is stopped, the machine is handed back and `client.ispaused()`
returns to reflecting whether live playback is paused.

The command line's `--dump-type` / `--dump-name` / `--dump-length` still exist
and still work; that is a different thing, for a build machine dumping a run
nobody is watching.
