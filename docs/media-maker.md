# The Reproducible Media Maker: a folder becomes one file

A project stores names and SHA1s and never paths (docs/project.md), and miniBox
binds every mounted file to the savestate by hash. Both are the same promise:
anybody holding files matching the hashes can replay the movie. A game that was
dumped as a FOLDER - a PlayStation 3 disc, a floppy's worth of DOS - cannot make
that promise, because a directory has no hash.

So the folder becomes one file. The point is not that it becomes A file but that
it becomes the SAME file for everyone who packs it: the bytes depend on the
contents and the names, and on nothing else. The precedent is
TASEmulators/iso_maker, which drives xorriso to the same end.

**Tools > Reproducible Media Maker**, next to the cache manager. Choose the
folder, the shape, and where to write it; the bar and the current file name show
the work; Cancel stops it and leaves nothing behind. Closing the window while a
file is being made asks first, and stops it only on Yes (issue 503).

Browse... starts in the ROM folder set in Config > Paths; when none is set
there, in the folder that held the last folder picked; and before anything
was picked, where a game's dialog opens (where the last game came from,
while Always use recent path for ROMs is on). Save as... starts where the
file to write is named, and with none named yet, as Browse... does (issue
702).

## What is deliberately left out

Each of these is a way for the packing machine to leak into the output, and each
is closed on purpose. They are listed because forgetting one is invisible - the
image works perfectly and simply hashes differently on the next machine.

| Channel | What is written instead |
| --- | --- |
| Modification times | A fixed date: `(0 << 9) \| (1 << 5) \| 1` in DOS form, in the zip and in the FAT12 directory alike |
| Mode bits | A constant external-attributes word in the zip (`0100644` for a file, `040755` for an empty folder); no Rock Ridge in the ISO, so the format cannot record a mode at all |
| Directory order | Entries sorted by the BYTES of the relative path, never by the locale's collation |
| Invented identifiers | FAT12's volume serial is zero, where DOS wrote the moment of formatting |
| Symlinks and specials | Skipped, collected with `symlink_status` rather than followed - what a link points at is not in the folder |

`mediaCollect` walks the tree and returns that sorted list; every writer takes it
already sorted and adds nothing of its own.

**An empty folder is packed** (user-decided, 2026-12-15). A folder with no file
anywhere below it and no folder inside it, a game's empty SAVE folder for
example, is in the list as a folder, and each shape writes it as one: a member
named `SAVE/` with nothing in it in the zip (a directory, `040755`), a folder
record in the ISO, and a directory entry with its own cluster on the floppy,
counted when the floppy's room is checked. A folder that holds only empty
folders is made on the way to them, and a folder that holds only links, which
are not packed, is empty. Before, such a folder was left out without a word,
and a game that expects it found an image without it. Only images of folders
that hold an empty folder change: any other folder packs to the same bytes,
and so the same SHA1, as before. A folder with no file anywhere in it is still
refused.

## The three shapes

**Stored zip (.zip).** No compression, so a core reads a member by seeking to it
exactly as it would read the file loose, at the same size on disk as the folder.
Zip64 is used per member and only where a member needs it. This writer patches
each CRC behind itself by seeking back, so it cannot hash as it writes: it sets
`hashing = false` and the digest is taken from the finished file. Hashing bytes
that are later overwritten would not be slower, it would be wrong.

**ISO 9660 + Joliet (.iso).** What the disc cores want. Two directory trees are
built over one node tree: the primary one with its short names, and the Joliet
one carrying the real names as UCS-2. That is exactly what rpcs3's
`Loader/ISO.cpp` reads - it scans descriptors in 2048-byte steps for type 1 and
type 2, decodes UCS-2 from the second, and strips a trailing `;1` or `.` from
either. Joliet's name limit is enforced by deterministic truncation, and
uniqueness settled deterministically after it: a name that collides gets the
first counter no other name in the folder has. The path tables list folders
by level, then by their parent's number, then by name, as ECMA-119 says; each
table numbers its folders by its own names (since 2026-10-15; before, a level
was in name order only, which mixed the folders of different parents).

The records inside each folder are written folders first, then files, each in
the byte order of its name on the disk (so `B.TXT` comes before `a.txt`), in
both trees. ECMA-119 (section 9.3) asks for another order: by the name written
in the image, with files and folders together. The order is kept as it is on
purpose (user-decided, 2026-12-15). Changing it would change the bytes, and so
the SHA1, of almost every image made so far, every PlayStation 3 image among
them, and no reader in use is known to need the standard's order. This is to
be looked at again if a reader that depends on the order turns up.
`test_media.cpp` holds the order.

A single file of 4 GiB or more is REFUSED by name, with the sentence saying
which file: an ISO 9660 directory record cannot describe one, and an image that
silently dropped or truncated it would be a worse outcome than not being built.
A 15 GB game made of ordinary-sized files is fine, and that is the case this was
built for.

When that file looks like an earlier image or archive (its name ends in .iso,
.zip, .img, .7z or .rar, or holds "(Media Maker"), the message says so and asks
for the file to be moved out of the folder, instead of advising a zip. The
guess only words the message: such a file is still packed when it is under
4 GiB, since a game may hold one. Most of these are an image the Media Maker
wrote into the folder on an earlier run (issue 633).

**The file is never written inside the folder.** For every shape, a file to write
that lies inside the folder being packed is refused before anything is read,
with a message naming both. Otherwise the new image would hold the old one, and
itself. The two paths are compared in full after `..` and links are resolved
(and with the case ignored on Windows), so `folder/../folder/x.zip` is caught and
a sibling such as `folder2/x.zip` is not. The check is in the engine
(`mediaMake`), so the window, Lua and the tests get it alike; the window shows
the message in the result line as soon as Make is pressed.

**A question before packing a folder that holds a packed game (issue 637).**
When Make is pressed and the folder holds, at any depth, files whose names look
like an earlier image or archive (the same rule as above: .iso, .zip, .img, .7z,
.rar, or "(Media Maker" in the name; .bin is not on the list), nothing is written
yet. The window asks: "This folder already holds files that look like a packed
game", with the first five names and "and N more", "They will be packed inside
the new file. Pack anyway?", and the buttons Pack anyway and Cancel. Cancel
writes nothing. Pack anyway packs everything, those files included, as before:
nothing is ever left out because of its name. When there are no such files, there
is no question. The folder picker shows only folders, so a person could not see
such a file there.

The rule and the search are the engine's (`ce_media_earlier_images` in the C
interface: the relative paths, sorted, one per line). The `mediaMaker` view
model searches in its worker, so a big folder does not hold the window, and
exposes `packQuestion` (the words, "" while none is asked); `answerPack` with
true or false answers it. A script does the same: `make`, wait for `packQuestion`
to be set, then `answerPack`. Choosing another folder, file or shape drops the
question. The search skips links and reads no file, as packing does.

**FAT12 floppy (.img).** Standard PC floppy geometries of 1440 KB (80x2x18,
1 sector/cluster, 9-sector FATs, 224 root entries, media `F0`), 1200 KB
(80x2x15, 1 sector/cluster, 7-sector FATs, 224 root entries, media `F9`),
720 KB (80x2x9, 2 sectors/cluster, 3-sector FATs, 112 root entries, media
`F9`), and 360 KB (40x2x9, 2 sectors/cluster, 2-sector FATs, 112 root entries,
media `FD`). Names are 8.3, made deterministically with `~n` counters where
they collide, past any name already given. What does not fit is refused rather
than quietly left out. Leave the Folder empty to create a formatted blank
floppy; pass optional `;`-separated `C:H:S=HEX` or `C:H:S:OFFSET=HEX` sector
writes (through `ce_media_make_floppy` or the Media Maker window) to patch raw
bytes into specific sectors after formatting, e.g. `38:0:3=0606;39:0:3=0606`
for copy-protection key disks. The boot sector carries a small program of our
own (since 2026-10-15): a machine that boots from the floppy is told it holds
files and no system, and a key starts the boot again, as with a DOS data
floppy. Before, it held zeros, which a machine ran into whatever followed.

## The PlayStation 3 exception

Sectors 0 to 15 are reserved and mean nothing to ISO 9660. A PlayStation 3 disc
keeps its encryption region table there, and rpcs3 does not treat it as
optional: it reads a big-endian region count from the first four bytes, refuses
a count below 1 as not a PS3 ISO, and the EBOOT is then never found - the user
sees only "Invalid file or folder".

An image built from a decrypted dump has exactly one region and it is not
encrypted, so that is what is written: count 1, one region ending at the last
sector, the region end at offset `12 + i * 4`. Only for an image that looks like
a PS3 disc, which is `PS3_DISC.SFB` at the root; any other console's image keeps
the zeros it has always had, because the table would mean nothing there.

## Where it lives

The packing is the engine's, because every row of that table is a correctness
question and correctness belongs where the tests are:

- `media_maker.hpp` - `MediaFormat`, `MediaEntry`, `MediaProgress`,
  `mediaCollect`, `mediaMake`, and one `mediaWrite*` per shape.
- `media_maker.cpp` - the walk, the sort, the zip writer, and the C ABI:
  `ce_media_make`, `ce_media_make_floppy`, `ce_media_last_sha1`, `ce_media_last_error`.
- `media_iso.cpp`, `media_fat12.cpp` - a shape each.
- `sha1.hpp` - `Sha1Stream`, so the digest is taken as the bytes go out rather
  than by reading a 15 GB file back.

`MediaProgress` returns false to cancel, and a cancelled or failed run leaves no
output file: a half-written image that still looks like an image is worse than
no image at all. The error is a sentence; `"cancelled"` is the one the window
recognises and reports as "Cancelled; nothing was written."

The image is written under a temporary name beside it (`<name>.writing`) and
takes its name only when every byte reached the disk and the file closed
(2026-10-18). A run that fails or is cancelled leaves an image that was
already there as it was; it used to delete it. A close that fails, which is
how a full disk can show itself, fails the run instead of reporting an image.

A file in the folder that cannot be looked at stops the run, named; it used
to be left out without a word (2026-10-18). Names inside the image are worked
out from the paths alone, so a folder on a network share packs on Windows too.
When names clash and one gets a counter (~2, _2), the counter is never a later
file's own name.

The window (`source/ui/qt/MediaMaker.qml`) chooses, shows and cancels, and decides
nothing about the bytes. The bar is repainted from the packing thread at most
every 50 ms, because a disc is millions of callbacks and a window that paints
them all is a window that stops the work.

## The proof

`test_media.cpp` holds what the format promises rather than what the code does:
the same tree packs to the same SHA1 after its timestamps, mode bits and read
order have all been disturbed; a zip round-trips; a cancel leaves nothing on
disk, and a cancel or a full disk (a file size limit, on Linux) leaves the
image that was there, in each format; progress is monotonic; a folder with no file in it is refused, and an empty
folder inside one is packed in each shape while a tree without one keeps its
SHA1; a small ISO is read
back by a Joliet reader written for the test; the PS3 region table is present
for a PS3-shaped tree and absent otherwise; and the FAT12 cases, including what
does not fit.

`MediaMakerFormTests` holds the window's rules, including a geometric check that
no label overlaps a field - the greenzone budgets dialog shipped with exactly
that bug and no test of behaviour could have seen it.
