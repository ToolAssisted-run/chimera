# Translations

Chimera can be shown in other languages. This document says how its texts
are kept, how the language is chosen, and how a language is added or
corrected.

## The rules

The owner set these on 2026-10-28:

1. Every text Chimera shows a person is a named key (for example
   `common.file`) whose words are in a language table. English is one of
   the tables.
2. No text is written into the code itself.
3. Every language Chimera has gives every key.
4. The same holds for the cores, their settings included: each core
   package carries tables of its own, one per language.

What counts is what a person reads: the window, its messages and errors,
and what a core declares. These are not translated: the logs written for
developers (the core log, standard error), names in file formats, the
descriptions of Lua functions, of MCP tools and of view-model properties
(they describe English function names), chimera-run's own output (a tool
for tests), control names such as `P1 Up` (identifiers that movies, key
bindings and scripts use), and names that are data rather than writing:
game titles, MAME's machine names, the community's patch and cheat names.

What the MCP server sends an agent is English, as the descriptions of its
tools are (user-decided, 2026-12-15): its answers and refusals are in
English whatever language the window is in. The server without a window
and the window do not always use the same words for the same refusal. The
MCP Server window's own texts are still translated, as are the branch and
the undo step an agent's change makes, which a person reads in TAStudio.
`tools/check-texts.py` leaves English, file by file, what is handed to the
calls that answer an agent: in `mcp_vm.cpp`, `refuse`, `answer` and
`Json::string` (not `std::string`); in `session_vm.cpp`, `mcpAnswer`,
`mcpAnswerOnMachine` and `forAgent`; in the window's `main.cpp`,
`mcpAnswer`. Three kinds of text still reach an agent in
the window's language: an error a window's own command gave, which the
server passes on as it is; a Lua error, which the Lua Console shows a person
too; and the refusals of `create_project` that the New Project window's
code words (the `agent.*` keys).

The errors and messages of Chimera's Lua functions are translated like
every other text (user-decided, 2026-12-15): the functions written in Lua
(`lua_libraries.cpp`) say them through `tr`, a function only the libraries
hold, and a script does not see. Five stay English because they are
BizHawk's own words and a script written for BizHawk may match on them:
`emu.setrenderplanes`'s "SetRenderPlanes is not supported by this build",
`client.setwindowsize`'s "Invalid window size", `client.show_future`'s
"Invalid number of future frames for timeout", `gui.use_surface`'s "Surface
name cannot be nil" and `movie.save`'s "File ... already exists, will not
overwrite". Each of their lines ends with the comment
`-- BizHawk's words`, and `tools/check-texts.py` fails on any other English
text that the libraries hand to `error`, `print` or `console.log`. The check
knows the five texts: a line with the comment whose text is not one of them,
or a sixth line with the comment, fails it too.

Proper nouns are never translated (owner, 2026-10-31): Chimera is always
Chimera, and the names of other programs and services (TAStudio, GitHub,
Lua, Windows, OpenGL, ffmpeg) are written as they are. A language whose
grammar puts endings on names says the sentence with a common noun beside
the name instead: "v programu Chimera", "Chimera-ohjelman", "MCP-serveren i
Chimera". A particle written in another script, as Korean's and Japanese's
are, leaves the name whole and is kept.

A bug report is the exception the other way: its first lines are in the
English of the issue form, whatever language the window is in, so Help >
Copy Version Info and Report an Issue write "Commit 1a2b3c4d5 (...)" while
the About box names the build in the window's language.

## The tables

`languages/<code>.json`, one file per language, `en.json` among them:

```json
{
	"name": "Deutsch",
	"english": "German",
	"texts": {
		"common.file": "&Datei",
		"display_config.framerate_hz": "Bildrate: %1 Hz",
		"main.frozen_addresses": { "one": "%n Adresse", "other": "%n Adressen" }
	}
}
```

- `name` is the language's name in itself; `english` its name in English.
- A key is lowercase words joined by `_`, after the window or the subject
  they belong to and a dot. `common.` holds texts many windows share.
- `%1` to `%9` are filled in by the program. A text that depends on a
  number has one form per plural category of its language (`one`, `few`,
  `many`, `other`, as the CLDR names them), and `%n` is that number.
- `&` before a letter marks a menu's shortcut letter; `&&` is an `&`. No
  two items of one menu share a letter, in any language (2026-12-15). File
  and Edit keep theirs. Where the natural letter is taken, mark the next
  free letter of the same word, and only when the word has none, a letter
  of another word; never a letter inside a name such as TAStudio or an
  abbreviation such as RAM. Japanese, Korean and Chinese put the English
  item's letter in brackets after the text.

The build copies the tables beside the engine (`languages/` in the build
folder, `lib/languages/` in a bundle), and the engine reads them when the
program runs. A program in a bundle's `bin/` folder, such as `chimera-run`,
which has the engine compiled in, reads them from `lib/languages/` beside it. The window asks for a key with `qsTrId("key")`, which the
engine answers from the table in use; the engine and the view models ask
through `ce_text`. A key that a table lacks shows as the key itself, so a
missing one is seen.

## A core's texts

A core package carries its own tables, `languages/<code>.json` inside the
package, one for every language Chimera has. They have only `texts`; the
language is Chimera's.

What a core declares holds keys of them, never words: in `waterbox.config`
a setting's `display`, `description` and `optionLabels`, a firmware entry's
`display`, `description` and `label` and the `label` of each known dump in
its `sha1s`, a preset's `label` and `description`,
the texts of each of its own tools in `tools` (`menu`, `description`,
the inputs' and outputs' `label`, the options' `display` and `description`),
a window's `menu` in `windows`, and the `help` of each of its own Lua
functions in `luaFunctions`, of each argument and of each value returned
(issue 711); in `file_slots.json` a slot's
`title`, `help` and `nameHelp`. The engine gives the window these files with
every key replaced by its text in the language in use
(`ce_package_entry_texts`).

So does what the core returns while it runs: the reason `Init` refused
(`GetLoadError`), the answers of `SuggestSettings` and `RunTool` (a note,
a refusal, what a tool did, the game's own settings and firmware), the game's
settings (`GetGameSettings`), its properties' descriptions, and a refusal of
one of its own Lua functions. The values a Lua function returns are data,
and are never translated. In a JSON
answer only the strings that are keys change; the rest stays byte for byte,
so a number no double holds is not rounded.

A text with arguments is its key followed by each argument after a 0x1F
byte: `error.not_loaded` 0x1F `game.bin` is the text of `error.not_loaded`
with `%1` replaced by `game.bin`. In JSON the byte is written `\u001f`; in C
it is best a string of its own, `#define TEXT_ARG "\x1f"`, written
`"error.not_loaded" TEXT_ARG "%s"`, since a hex escape takes every hex digit
after it. A key with plural forms takes its count as the first argument
(`%n`, which is `%1` too). An argument that is itself a key is its text, so
an emulator's own reason can sit inside the core's sentence; such a reason
separates its own arguments with a 0x1E byte (`TEXT_INNER "\x1e"` in C), and
reads the same when it is shown on its own. A report of several sentences is
several texts, each after a 0x1D byte, and is shown a line each.

A package with no table for the language in use, or a table without a
key, shows its English; one with no English either shows the first table it
has that holds the key, in the order Chimera lists its languages (owner,
2026-10-29). Nothing about a missing or broken table stops a core. A string
that is no key of any table is shown as it is. These stay as they are, being
names rather than writing: control names, option values, memory domain,
bus, register, surface and drive names, a property's name, group and value
names (scripts use them), and data the core reads from its emulator or a
database, such as an arcade game's dip switches or a patch's name. So do
the reasons an emulator gives in its own words, which a core passes on as
an argument: among them those of the core's stand-ins for what a sandbox
lacks (a network, a disc drive, a second graphics context), which answer
the emulator in its terms and which it reports as its own.

## How the language is chosen

Config > Language lists every table there is, each language named in
itself and then in English, whatever language the window is in:
"Deutsch - German", "Nederlands - Dutch", and English alone (owner,
2026-10-31, issue 430). A dash parts them, since some names have
brackets of their own (Brazilian Portuguese's). The window's texts
change at once.

The choice is remembered (`customize.language` in the window's settings).
At the first open, when nothing is remembered yet, the window takes the
first of the system's languages it has a table for - a more precise name
first, then the general one, so a Canadian French system takes `fr` and a
Brazilian one `pt` - and English when there is none. That choice is then
remembered too, so a later change of the system's language does not change
Chimera's (owner, 2026-10-28). A remembered language whose table is gone is
chosen again the same way.

In every language but English the Language menu's own name carries
"(Language)" beside it, so a person who picked a language they cannot read
can find the way back.

## The languages

There are 26: English (`en`), German (`de`), Spanish (`es`), French
(`fr`), Italian (`it`), Japanese (`ja`), Brazilian Portuguese (`pt`),
Simplified Chinese (`zh_CN`), Korean (`ko`), Traditional Chinese
(`zh_TW`), Russian (`ru`), Ukrainian (`uk`), Polish (`pl`), Czech (`cs`),
Dutch (`nl`), Swedish (`sv`), Danish (`da`), Norwegian Bokmal (`nb`),
Finnish (`fi`), Turkish (`tr`), Hungarian (`hu`), Romanian (`ro`), Greek
(`el`), Indonesian (`id`), Vietnamese (`vi`) and Catalan (`ca`). Every core
carries the same 26.

The texts in languages other than English were translated from the
English by an AI model (Claude), a language at a time, and checked by the
tests below; no speaker of each language has read them yet. A correction
from someone who speaks the language is welcome.

## Adding or correcting a language

A correction is an edit of one text in that language's file. A `%` before
a digit is read as one of the program's `%1` to `%9`, so a language that
writes the percent sign first (Turkish `%50`) spells a percentage out in
words.

A language is added as `languages/<code>.json` with every key `en.json`
has, and its code in `languages/meson.build`. The engine needs the
language's plural rule (`pluralForms` and `pluralForm` in
`source/engine/source/language.cpp`).

## The tests

`engine_language` checks every table against English: the same keys and
no others, the same `%1`..`%9`, the plural forms the language takes, a
menu's shortcut letter kept, the spaces and line breaks at either end
kept, and every proper noun the English text names there as it is
written, with no letter of the Latin alphabet glued to it (the list is
in `language.cpp`; a core package's own name is added for its tables). It also checks the plural rules, the filling of `%1`..`%9`, a
language used and another in its place, a core package's texts (keys with
arguments, plural forms, a key inside, JSON changed only where it holds a
key, a missing language shown in English) and the C calls. `translations`
checks the window's side: the language it starts in for a given system, a
remembered choice, and what `qsTrId` answers.
`menu letters` (`source/ui/qt/tests/menu-letters.py`) reads every
window's menus from the QML and fails when two items of one menu share a
shortcut letter in any table.

`texts` (`tools/check-texts.py`) finds words written into Chimera's code:
string literals that read as words and are none of what the rules leave
English. Identifiers that happen to be English words (hotkey names, the
on-screen elements, config names) are listed in
`tools/check-texts-identifiers.txt`.

For the cores, `test-packages` checks every installed package: a table for
every language Chimera has, each against the package's English as above
(its proper nouns too),
and every text field of its declarations a key of it, given every argument
its text uses. What a core's code returns only the code knows:
`tools/check-core-texts.py <core checkout>` reads the core's own sources and
says each key-like string not in its English table and each key of the
table nothing names. `synth_texts` runs it on the synthetic core, and the
witness's `E:core-text` sees a refusal the synthetic core gives as a key
with an argument reach chimera-run in English.
