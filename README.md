<p align="center">
	<picture>
		<source media="(prefers-color-scheme: dark)" srcset="docs/Chimera.icon/Assets/icon-dark.svg">
		<img src="docs/Chimera.icon/Assets/icon.svg" alt="Chimera - four pixel modules around the beast's eye" width="112" align="middle">
	</picture>
	&nbsp;&nbsp;
	<picture>
		<source media="(prefers-color-scheme: dark)" srcset="docs/logotype-dark.svg">
		<img src="docs/logotype.svg" alt="CHIMERA" width="264" align="middle">
	</picture>
</p>

<p align="center">Chimera is a modular frontend for creating tool-assisted speedruns (TAS)</p>

<p align="center">
	<a href="https://github.com/ToolAssisted-run/chimera/actions/workflows/ci.yml"><img src="https://github.com/ToolAssisted-run/chimera/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
	<a href="https://github.com/ToolAssisted-run/chimera/releases"><img src="https://img.shields.io/github/downloads/ToolAssisted-run/chimera/total?label=downloads&color=8A63E8" alt="Downloads"></a>
	<a href="#cores"><img src="https://img.shields.io/badge/cores-87%20official%20%2B%2011%20third--party-2DB3A6" alt="Cores"></a>
	<a href="https://discord.gg/VsKDT9XB6u"><img src="https://img.shields.io/discord/1537060793894314097?logo=discord&logoColor=white&label=discord&color=5865F2" alt="toolAssisted.run on Discord"></a>
</p>

<p align="center">
	<a href="https://github.com/ToolAssisted-run/chimera"><img src="docs/star.svg" alt="Enjoying Chimera? Give it a star on GitHub" height="28" align="middle"></a>
	<a href="https://github.com/ToolAssisted-run/chimera"><img src="https://img.shields.io/github/stars/ToolAssisted-run/chimera?style=for-the-badge&logo=github&label=stars&labelColor=2DB3A6&color=8A63E8" alt="GitHub stars" height="28" align="middle"></a>
</p>

<table align="center">
<thead>
<tr>
<th align="center">Modern systems</th>
<th align="center">Classic systems</th>
</tr>
</thead>
<tbody>
<tr>
<td align="center" valign="middle"><img src="https://raw.githubusercontent.com/ToolAssisted-run/.github/main/showcase/chimera-ps3.webp" alt="PlayStation 3 - Ultra Street Fighter IV in Chimera" width="350"><br><sub><b>PlayStation 3</b> (<a href="https://github.com/ToolAssisted-run/chimera-core-rpcs3">RPCS3</a>) &middot; <i>Ultra Street Fighter IV</i></sub></td>
<td align="center" valign="middle"><img src="https://raw.githubusercontent.com/ToolAssisted-run/.github/main/showcase/chimera-nes.webp" alt="NES - Castlevania in Chimera" width="350"><br><sub><b>NES</b> (<a href="https://github.com/ToolAssisted-run/chimera-core-quickerneshawk">QuickerNesHawk</a>) &middot; <i>Castlevania</i></sub></td>
</tr>
<tr>
<td align="center" valign="middle"><img src="https://raw.githubusercontent.com/ToolAssisted-run/.github/main/showcase/chimera-switch.webp" alt="Nintendo Switch - Ultra Street Fighter II in Chimera" width="350"><br><sub><b>Nintendo Switch</b> (<a href="https://github.com/mayonnaisegoodfellas/chimera-core-eden">Eden</a>) &middot; <i>Ultra Street Fighter II</i></sub></td>
<td align="center" valign="middle"><img src="https://raw.githubusercontent.com/ToolAssisted-run/.github/main/showcase/chimera-genesis.webp" alt="Mega Drive / Genesis - Prince of Persia in Chimera" width="350"><br><sub><b>Mega Drive / Genesis</b> (<a href="https://github.com/ToolAssisted-run/chimera-core-gpgx">Genesis Plus GX</a>) &middot; <i>Prince of Persia</i></sub></td>
</tr>
<tr>
<td align="center" valign="middle"><img src="https://raw.githubusercontent.com/ToolAssisted-run/.github/main/showcase/chimera-xbox.webp" alt="Xbox - Soulcalibur II in Chimera" width="350"><br><sub><b>Xbox</b> (<a href="https://github.com/ToolAssisted-run/chimera-core-xemu">xemu</a>) &middot; <i>Soulcalibur II</i></sub></td>
<td align="center" valign="middle"><img src="https://raw.githubusercontent.com/ToolAssisted-run/.github/main/showcase/chimera-n64.webp" alt="Nintendo 64 - Super Mario 64 in Chimera" width="350"><br><sub><b>Nintendo 64</b> (<a href="https://github.com/ToolAssisted-run/chimera-core-ares">ares</a>) &middot; <i>Super Mario 64</i></sub></td>
</tr>
<tr>
<td align="center" valign="middle"><img src="https://raw.githubusercontent.com/ToolAssisted-run/.github/main/showcase/chimera-flash.webp" alt="Flash - Corporate Climber in Chimera" width="350"><br><sub><b>Flash</b> (<a href="https://github.com/ToolAssisted-run/chimera-core-ruffle">Ruffle</a>) &middot; <i>Corporate Climber</i></sub></td>
<td align="center" valign="middle"><img src="https://raw.githubusercontent.com/ToolAssisted-run/.github/main/showcase/chimera-dos.webp" alt="MS-DOS - Grand Prix Circuit in Chimera" width="350"><br><sub><b>MS-DOS</b> (<a href="https://github.com/ToolAssisted-run/chimera-core-dosbox-x">DOSBox-X</a>) &middot; <i>Grand Prix Circuit</i></sub></td>
</tr>
</tbody>
</table>

## Goals

- **Modularity.** The frontend contains no emulation core and no system-specific knowledge. Cores are external, self-contained packages (`.chimeraCore`), each maintained in its own repository under its own license, loaded explicitly like a ROM. Chimera includes none and downloads none.

- **Performance.** All functional machinery (the sandbox host, movies, savestates, file formats, the running machine itself) lives in `libchimera`, a native C++ engine the GUI calls into.

- **Stronger reproducibility guarantees.** Every core runs inside the [miniBox](https://github.com/ToolAssisted-run/chimera-common-minibox) sandbox, so the same project and input files play the same movie on any machine.

## Cores

Chimera does not include cores and does not download them. To use a core, download its `.chimeraCore` package from the core's own project (linked below) or build it yourself, and put it in the `cores` folder beside Chimera.

| Category | Official cores (87) |
| --- | --- |
| **Multi-system** (3) | [Mesen](https://github.com/ToolAssisted-run/chimera-core-mesen) &middot; [ares](https://github.com/ToolAssisted-run/chimera-core-ares) &middot; [Mednafen](https://github.com/ToolAssisted-run/chimera-core-mednafen) |
| **Nintendo** (11) | [quickerNES](https://github.com/ToolAssisted-run/chimera-core-quickernes) &middot; [QuickerNesHawk](https://github.com/ToolAssisted-run/chimera-core-quickerneshawk) &middot; [Snes9x](https://github.com/ToolAssisted-run/chimera-core-snes9x) &middot; [bsnes v115](https://github.com/ToolAssisted-run/chimera-core-bsnes115) &middot; [Dolphin](https://github.com/ToolAssisted-run/chimera-core-dolphin) &middot; [Cemu](https://github.com/ToolAssisted-run/chimera-core-cemu) &middot; [Azahar](https://github.com/ToolAssisted-run/chimera-core-azahar) &middot; [melonDS](https://github.com/ToolAssisted-run/chimera-core-melonds) &middot; [Gambatte](https://github.com/ToolAssisted-run/chimera-core-gambatte) &middot; [Gearboy](https://github.com/ToolAssisted-run/chimera-core-gearboy) &middot; [mGBA](https://github.com/ToolAssisted-run/chimera-core-mgba) |
| **Sega** (5) | [Genesis Plus GX](https://github.com/ToolAssisted-run/chimera-core-gpgx) &middot; [Gearsystem](https://github.com/ToolAssisted-run/chimera-core-gearsystem) &middot; [Flycast](https://github.com/ToolAssisted-run/chimera-core-flycast) &middot; [Supermodel](https://github.com/ToolAssisted-run/chimera-core-supermodel) &middot; [Odin](https://github.com/ToolAssisted-run/chimera-core-odin) |
| **PlayStation & Xbox** (9) | [DuckStation](https://github.com/ToolAssisted-run/chimera-core-duckstation) &middot; [PCSX-Reloaded](https://github.com/ToolAssisted-run/chimera-core-pcsxr) &middot; [Pokket](https://github.com/ToolAssisted-run/chimera-core-pokket) &middot; [PCSX2](https://github.com/ToolAssisted-run/chimera-core-pcsx2) &middot; [PPSSPP](https://github.com/ToolAssisted-run/chimera-core-ppsspp) &middot; [Vita3K](https://github.com/ToolAssisted-run/chimera-core-vita3k) &middot; [RPCS3](https://github.com/ToolAssisted-run/chimera-core-rpcs3) &middot; [xemu](https://github.com/ToolAssisted-run/chimera-core-xemu) &middot; [Xenia](https://github.com/ToolAssisted-run/chimera-core-xenia) |
| **Arcade** (2) | [FBNeo](https://github.com/ToolAssisted-run/chimera-core-fbneo) &middot; [MAME](https://github.com/ToolAssisted-run/chimera-core-mame) |
| **Classic Consoles & Handhelds** (10) | [Geargrafx](https://github.com/ToolAssisted-run/chimera-core-geargrafx) &middot; [Gearlynx](https://github.com/ToolAssisted-run/chimera-core-gearlynx) &middot; [MAME Home Systems](https://github.com/ToolAssisted-run/chimera-core-mamehome) &middot; [XaviXEmu](https://github.com/ToolAssisted-run/chimera-core-xavixemu) &middot; [Opera](https://github.com/ToolAssisted-run/chimera-core-opera) &middot; [OpenCDi](https://github.com/ToolAssisted-run/chimera-core-opencdi) &middot; [Zeebx](https://github.com/ToolAssisted-run/chimera-core-zeebx) &middot; [Stella](https://github.com/ToolAssisted-run/chimera-core-stella) &middot; [Gearcoleco](https://github.com/ToolAssisted-run/chimera-core-gearcoleco) &middot; [Virtual Jaguar](https://github.com/ToolAssisted-run/chimera-core-virtualjaguar) |
| **PC & Home Computers** (15) | [AppleWin](https://github.com/ToolAssisted-run/chimera-core-applewin) &middot; [PUAE](https://github.com/ToolAssisted-run/chimera-core-puae) &middot; [VICE](https://github.com/ToolAssisted-run/chimera-core-vice) &middot; [Fuse](https://github.com/ToolAssisted-run/chimera-core-fuse) &middot; [ZEsarUX](https://github.com/ToolAssisted-run/chimera-core-zesarux) &middot; [blueMSX](https://github.com/ToolAssisted-run/chimera-core-bluemsx) &middot; [MAME X68000](https://github.com/ToolAssisted-run/chimera-core-x68k) &middot; [Geartowns](https://github.com/ToolAssisted-run/chimera-core-geartowns) &middot; [DOSBox-X](https://github.com/ToolAssisted-run/chimera-core-dosbox-x) &middot; [PCem](https://github.com/ToolAssisted-run/chimera-core-pcem) &middot; [86Box](https://github.com/ToolAssisted-run/chimera-core-86box) &middot; [PCBox](https://github.com/ToolAssisted-run/chimera-core-pcbox) &middot; [QEMU](https://github.com/ToolAssisted-run/chimera-core-qemu) &middot; [Geardox](https://github.com/ToolAssisted-run/chimera-core-geardox) &middot; [BoxedWine](https://github.com/ToolAssisted-run/chimera-core-boxedwine) |
| **Fantasy, Mobile & Game Engines** (14) | [Cadmium](https://github.com/ToolAssisted-run/chimera-core-cadmium) &middot; [TIC-80](https://github.com/ToolAssisted-run/chimera-core-tic80) &middot; [Uzem](https://github.com/ToolAssisted-run/chimera-core-uzem) &middot; [Ruffle](https://github.com/ToolAssisted-run/chimera-core-ruffle) &middot; [EKA2L1](https://github.com/ToolAssisted-run/chimera-core-eka2l1) &middot; [touchHLE](https://github.com/ToolAssisted-run/chimera-core-touchhle) &middot; [FreeJ2ME-Plus](https://github.com/ToolAssisted-run/chimera-core-freej2me) &middot; [Godot 4.7](https://github.com/ToolAssisted-run/chimera-core-godot47) &middot; [Godot 4.6](https://github.com/ToolAssisted-run/chimera-core-godot46) &middot; [Godot 4.5](https://github.com/ToolAssisted-run/chimera-core-godot45) &middot; [Godot 4.4](https://github.com/ToolAssisted-run/chimera-core-godot44) &middot; [OpenBOR](https://github.com/ToolAssisted-run/chimera-core-openbor) &middot; [Ikemen GO](https://github.com/ToolAssisted-run/chimera-core-ikemen) &middot; [ScummVM](https://github.com/ToolAssisted-run/chimera-core-scummvm) |
| **Games** (18) | [SDLPoP](https://github.com/ToolAssisted-run/chimera-core-sdlpop) &middot; [SDLPoP2](https://github.com/ToolAssisted-run/chimera-core-sdlpop2) &middot; [OpenSamurai](https://github.com/ToolAssisted-run/chimera-core-opensamurai) &middot; [SyndicatFX](https://github.com/ToolAssisted-run/chimera-core-syndicatfx) &middot; [rawgl](https://github.com/ToolAssisted-run/chimera-core-rawgl) &middot; [RSDKv3](https://github.com/ToolAssisted-run/chimera-core-rsdkv3) &middot; [RSDKv4](https://github.com/ToolAssisted-run/chimera-core-rsdkv4) &middot; [RSDKv5](https://github.com/ToolAssisted-run/chimera-core-rsdkv5) &middot; [RSDKv5U](https://github.com/ToolAssisted-run/chimera-core-rsdkv5u) &middot; [Sonic 3 A.I.R.](https://github.com/ToolAssisted-run/chimera-core-sonic3air) &middot; [DSDA-Doom](https://github.com/ToolAssisted-run/chimera-core-dsda) &middot; [UZDoom](https://github.com/ToolAssisted-run/chimera-core-uzdoom) &middot; [Open4DBoxing](https://github.com/ToolAssisted-run/chimera-core-open4dboxing) &middot; [fheroes2](https://github.com/ToolAssisted-run/chimera-core-fheroes2) &middot; [TheXTech](https://github.com/ToolAssisted-run/chimera-core-thextech) &middot; [OpenGMK](https://github.com/ToolAssisted-run/chimera-core-opengmk) &middot; [OpenSurge](https://github.com/ToolAssisted-run/chimera-core-opensurge) &middot; [Codename Engine](https://github.com/ToolAssisted-run/chimera-core-codenameengine) |

| Category | Third-party cores (11) |
| --- | --- |
| **Emulation** (10) | [UnrealSpeccyP](https://github.com/CloakTheLurker/chimera-core-unrealspeccyp) ([CloakTheLurker](https://github.com/CloakTheLurker)) &middot; [Eden](https://github.com/mayonnaisegoodfellas/chimera-core-eden) ([mayonnaisegoodfellas](https://github.com/mayonnaisegoodfellas)) &middot; [Gens-Rerecording](https://github.com/DmytroM1998/chimera-core-gens) ([DmytroM1998](https://github.com/DmytroM1998)) &middot; [NP2kai](https://github.com/ShinobiWannabe/chimera-core-np2kai) ([ShinobiWannabe](https://github.com/ShinobiWannabe)) &middot; [ZX-Poly](https://github.com/CloakTheLurker/chimera-core-zxpoly) ([CloakTheLurker](https://github.com/CloakTheLurker)) &middot; [AmiArcadia](https://github.com/CloakTheLurker/chimera-core-amiarcadia) ([CloakTheLurker](https://github.com/CloakTheLurker)) &middot; [Exodus](https://github.com/CloakTheLurker/chimera-repo-exodus) ([CloakTheLurker](https://github.com/CloakTheLurker)) &middot; [MAME 2003-Plus](https://github.com/CloakTheLurker/chimera-core-mame2003plus) ([CloakTheLurker](https://github.com/CloakTheLurker)) &middot; [Minima68](https://github.com/CloakTheLurker/chimera-core-minima68) ([CloakTheLurker](https://github.com/CloakTheLurker)) &middot; [Z80 TV Game](https://github.com/CloakTheLurker/chimera-core-z80tvgame) ([CloakTheLurker](https://github.com/CloakTheLurker)) |
| **Games** (1) | [SRB2](https://github.com/P-AS/chimera-core-srb2) ([P-AS](https://github.com/P-AS)) |

<details>
<summary><strong>Full list of cores and supported systems (87 official, 11 third-party)</strong></summary>

### Official cores

Made, published and supported by this project. Report a problem with one in [Chimera's issues](https://github.com/ToolAssisted-run/chimera/issues).

#### Emulation

| Core | Systems |
| --- | --- |
| [quickerNES](https://github.com/ToolAssisted-run/chimera-core-quickernes) | Nintendo Entertainment System / Famicom |
| [QuickerNesHawk](https://github.com/ToolAssisted-run/chimera-core-quickerneshawk) | Nintendo Entertainment System / Famicom, Famicom Disk System |
| [Mesen](https://github.com/ToolAssisted-run/chimera-core-mesen) | Nintendo Entertainment System / Famicom, Famicom Disk System (with the EPSM sound expansion), Super Nintendo, Super Game Boy, Game Boy / Game Boy Color, Game Boy Advance, PC Engine / TurboGrafx-16, SuperGrafx, PC Engine CD, Master System, Game Gear, SG-1000, ColecoVision, WonderSwan / WonderSwan Color, Pocket Challenge V2 |
| [ares](https://github.com/ToolAssisted-run/chimera-core-ares) | Nintendo Entertainment System / Famicom, Super Nintendo, Satellaview, Sufami Turbo, Nintendo 64, Nintendo 64DD, Game Boy / Game Boy Color, Game Boy Advance, Mega Drive / Genesis, Mega Drive 32X, Sega CD / Mega CD, Sega CD 32X, Master System, Game Gear, SG-1000, PlayStation, Atari 2600, Atari 5200, ColecoVision, MSX / MSX2, PC Engine / TurboGrafx-16 / SuperGrafx, PC Engine CD / TurboDuo, Neo Geo AES, Neo Geo Pocket / Color, WonderSwan / WonderSwan Color |
| [Snes9x](https://github.com/ToolAssisted-run/chimera-core-snes9x) | Super Nintendo |
| [bsnes v115](https://github.com/ToolAssisted-run/chimera-core-bsnes115) | Super Nintendo, Super Game Boy |
| [Dolphin](https://github.com/ToolAssisted-run/chimera-core-dolphin) | GameCube, Wii, Triforce (arcade) |
| [Cemu](https://github.com/ToolAssisted-run/chimera-core-cemu) | Wii U |
| [Azahar](https://github.com/ToolAssisted-run/chimera-core-azahar) | Nintendo 3DS / New Nintendo 3DS |
| [melonDS](https://github.com/ToolAssisted-run/chimera-core-melonds) | Nintendo DS, Nintendo DSi |
| [Gambatte](https://github.com/ToolAssisted-run/chimera-core-gambatte) | Game Boy / Game Boy Color, Super Game Boy, Game Boy Link (two to four Game Boys joined by cable) |
| [Gearboy](https://github.com/ToolAssisted-run/chimera-core-gearboy) | Game Boy / Game Boy Color, Super Game Boy, Game Boy Link (two Game Boys joined by cable) |
| [mGBA](https://github.com/ToolAssisted-run/chimera-core-mgba) | Game Boy Advance, Game Boy / Game Boy Color, Super Game Boy |
| [Genesis Plus GX](https://github.com/ToolAssisted-run/chimera-core-gpgx) | Mega Drive / Genesis, Sega CD / Mega CD, Master System, Game Gear, SG-1000, Sega Pico |
| [Gearsystem](https://github.com/ToolAssisted-run/chimera-core-gearsystem) | Master System, Game Gear, SG-1000, Gear-to-Gear and Mark III links (two consoles joined by cable) |
| [Flycast](https://github.com/ToolAssisted-run/chimera-core-flycast) | Dreamcast, Sega NAOMI / NAOMI 2 (arcade), Sammy Atomiswave (arcade) |
| [Supermodel](https://github.com/ToolAssisted-run/chimera-core-supermodel) | Sega Model 3, Model 2 and Model 1 (arcade) |
| [Odin](https://github.com/ToolAssisted-run/chimera-core-odin) | Sega Hikaru (arcade); its picture has only been seen on a software OpenGL so far |
| [Mednafen](https://github.com/ToolAssisted-run/chimera-core-mednafen) | Sega Saturn, Sega ST-V (arcade), Virtual Boy, PC-FX, Atari Lynx |
| [Geargrafx](https://github.com/ToolAssisted-run/chimera-core-geargrafx) | PC Engine / TurboGrafx-16, SuperGrafx, PC Engine CD |
| [Gearlynx](https://github.com/ToolAssisted-run/chimera-core-gearlynx) | Atari Lynx, ComLynx (two to four Lynxes joined by cable) |
| [FBNeo](https://github.com/ToolAssisted-run/chimera-core-fbneo) | Capcom CPS-1 / CPS-2 / CPS-3 (arcade), Neo Geo MVS (arcade), Neo Geo CD, Sega System 16 (arcade) |
| [MAME](https://github.com/ToolAssisted-run/chimera-core-mame) | Arcade (the arcade machines of MAME) |
| [MAME Home Systems](https://github.com/ToolAssisted-run/chimera-core-mamehome) | Atari 7800, Intellivision, Vectrex, Odyssey 2 / Videopac, Channel F, Amstrad CPC / CPC+ / GX4000, TI-83, BBC Micro, Super A'Can |
| [XaviXEmu](https://github.com/ToolAssisted-run/chimera-core-xavixemu) | XaviX plug-and-play TV games with plain controls (Excite Boxing, MX Dirt Rebel, IDATEN Jump) |
| [DuckStation](https://github.com/ToolAssisted-run/chimera-core-duckstation) | PlayStation, Namco System 11 (arcade), Konami GQ (arcade) |
| [PCSX-Reloaded](https://github.com/ToolAssisted-run/chimera-core-pcsxr) | PlayStation |
| [Pokket](https://github.com/ToolAssisted-run/chimera-core-pokket) | Sony PocketStation |
| [PCSX2](https://github.com/ToolAssisted-run/chimera-core-pcsx2) | PlayStation 2 |
| [PPSSPP](https://github.com/ToolAssisted-run/chimera-core-ppsspp) | PlayStation Portable |
| [Vita3K](https://github.com/ToolAssisted-run/chimera-core-vita3k) | PlayStation Vita |
| [RPCS3](https://github.com/ToolAssisted-run/chimera-core-rpcs3) | PlayStation 3 |
| [xemu](https://github.com/ToolAssisted-run/chimera-core-xemu) | Xbox |
| [Xenia](https://github.com/ToolAssisted-run/chimera-core-xenia) | Xbox 360 |
| [Opera](https://github.com/ToolAssisted-run/chimera-core-opera) | 3DO Interactive Multiplayer |
| [OpenCDi](https://github.com/ToolAssisted-run/chimera-core-opencdi) | Philips CD-i |
| [Zeebx](https://github.com/ToolAssisted-run/chimera-core-zeebx) | Zeebo |
| [Stella](https://github.com/ToolAssisted-run/chimera-core-stella) | Atari 2600 |
| [Gearcoleco](https://github.com/ToolAssisted-run/chimera-core-gearcoleco) | ColecoVision, Coleco ADAM |
| [Virtual Jaguar](https://github.com/ToolAssisted-run/chimera-core-virtualjaguar) | Atari Jaguar, Atari Jaguar CD |
| [Cadmium](https://github.com/ToolAssisted-run/chimera-core-cadmium) | CHIP-8, SUPER-CHIP, XO-CHIP and their relatives |
| [TIC-80](https://github.com/ToolAssisted-run/chimera-core-tic80) | TIC-80 (fantasy computer) |
| [Uzem](https://github.com/ToolAssisted-run/chimera-core-uzem) | Uzebox |
| [AppleWin](https://github.com/ToolAssisted-run/chimera-core-applewin) | Apple II / II Plus / IIe (and the Pravets, TK3000 and Base64A clones) |
| [PUAE](https://github.com/ToolAssisted-run/chimera-core-puae) | Commodore Amiga, Amiga CD32, Commodore CDTV |
| [VICE](https://github.com/ToolAssisted-run/chimera-core-vice) | Commodore 64 |
| [Fuse](https://github.com/ToolAssisted-run/chimera-core-fuse) | ZX Spectrum 16K / 48K / 128K / +2 / +3, Timex, Pentagon, Scorpion |
| [ZEsarUX](https://github.com/ToolAssisted-run/chimera-core-zesarux) | ZX Spectrum Next |
| [blueMSX](https://github.com/ToolAssisted-run/chimera-core-bluemsx) | MSX, MSX2, MSX2+, MSX turbo R |
| [MAME X68000](https://github.com/ToolAssisted-run/chimera-core-x68k) | Sharp X68000 |
| [Geartowns](https://github.com/ToolAssisted-run/chimera-core-geartowns) | Fujitsu FM Towns, FM Towns II and FM Towns Marty |
| [DOSBox-X](https://github.com/ToolAssisted-run/chimera-core-dosbox-x) | MS-DOS, Windows 3.1 / 95 / 98 |
| [PCem](https://github.com/ToolAssisted-run/chimera-core-pcem) | MS-DOS, Windows 3.1 / 95 / 98, Windows XP, Linux (x86) |
| [86Box](https://github.com/ToolAssisted-run/chimera-core-86box) | IBM PC compatibles: IBM PC, XT and AT, a 486 and a Pentium board (MS-DOS) |
| [PCBox](https://github.com/ToolAssisted-run/chimera-core-pcbox) | IBM PC compatibles: classic PC/XT/AT, 486, Pentium, Pentium II/III (i440BX) and Pentium 4 (i845) boards with NVIDIA RIVA TNT / GeForce 256 / GeForce2 cards (CPU software and Vulkan compute) |
| [QEMU](https://github.com/ToolAssisted-run/chimera-core-qemu) | IBM PC compatibles: a Pentium III-class PC with VGA, Sound Blaster 16 and floppy (MS-DOS, Windows 98, Linux) |
| [Geardox](https://github.com/ToolAssisted-run/chimera-core-geardox) | IBM PC compatibles: twelve PC/AT machines from a 386SX-20 to a Pentium 200 (MS-DOS) |
| [BoxedWine](https://github.com/ToolAssisted-run/chimera-core-boxedwine) | 32-bit Windows (with a user-supplied TinyCore+Wine rootfs) and 32-bit x86 Linux programs |
| [Ruffle](https://github.com/ToolAssisted-run/chimera-core-ruffle) | Flash |
| [EKA2L1](https://github.com/ToolAssisted-run/chimera-core-eka2l1) | Symbian / Nokia N-Gage |
| [touchHLE](https://github.com/ToolAssisted-run/chimera-core-touchhle) | iPhone OS 2.x-4.0 (iPhone, iPod touch and iPad apps) |
| [FreeJ2ME-Plus](https://github.com/ToolAssisted-run/chimera-core-freej2me) | J2ME (Java games of 2000s phones) |
| [Godot 4.7](https://github.com/ToolAssisted-run/chimera-core-godot47) | Godot 4.7 (games made with the Godot Engine) |
| [Godot 4.6](https://github.com/ToolAssisted-run/chimera-core-godot46) | Godot 4.6 |
| [Godot 4.5](https://github.com/ToolAssisted-run/chimera-core-godot45) | Godot 4.5 |
| [Godot 4.4](https://github.com/ToolAssisted-run/chimera-core-godot44) | Godot 4.0 to 4.4 |
| [OpenBOR](https://github.com/ToolAssisted-run/chimera-core-openbor) | OpenBOR (2D beat 'em up games) |
| [Ikemen GO](https://github.com/ToolAssisted-run/chimera-core-ikemen) | Ikemen GO (fighting games made with it, and M.U.G.E.N characters and stages) |
| [ScummVM](https://github.com/ToolAssisted-run/chimera-core-scummvm) | ScummVM (adventure games of LucasArts, Sierra and others, run from their own files) |

#### Games

One game each, run from the game's own files ([docs/game-cores.md](docs/game-cores.md)).

| Core | Games |
| --- | --- |
| [SDLPoP](https://github.com/ToolAssisted-run/chimera-core-sdlpop) | Prince of Persia (DOS) |
| [SDLPoP2](https://github.com/ToolAssisted-run/chimera-core-sdlpop2) | Prince of Persia 2: The Shadow and the Flame (DOS) |
| [OpenSamurai](https://github.com/ToolAssisted-run/chimera-core-opensamurai) | Sword of the Samurai (DOS) |
| [SyndicatFX](https://github.com/ToolAssisted-run/chimera-core-syndicatfx) | Syndicate (DOS) |
| [rawgl](https://github.com/ToolAssisted-run/chimera-core-rawgl) | Another World |
| [RSDKv3](https://github.com/ToolAssisted-run/chimera-core-rsdkv3) | Sonic CD (the 2011 remake) |
| [RSDKv4](https://github.com/ToolAssisted-run/chimera-core-rsdkv4) | Sonic the Hedgehog and Sonic the Hedgehog 2 (the 2013 remasters) |
| [RSDKv5](https://github.com/ToolAssisted-run/chimera-core-rsdkv5) | Sonic Mania |
| [RSDKv5U](https://github.com/ToolAssisted-run/chimera-core-rsdkv5u) | Sonic Origins (Sonic 1, Sonic 2, Sonic CD) |
| [Sonic 3 A.I.R.](https://github.com/ToolAssisted-run/chimera-core-sonic3air) | Sonic 3 & Knuckles (the A.I.R. remaster, from your own Sonic & Knuckles + Sonic 3 ROM) |
| [DSDA-Doom](https://github.com/ToolAssisted-run/chimera-core-dsda) | Doom, Doom II, Final Doom, Heretic, Hexen, Chex Quest, Freedoom |
| [UZDoom](https://github.com/ToolAssisted-run/chimera-core-uzdoom) | Doom-engine games and mods that need GZDoom/UZDoom (ZScript), with any IWAD: Doom, Doom II, Freedoom |
| [Open4DBoxing](https://github.com/ToolAssisted-run/chimera-core-open4dboxing) | 4D Sports Boxing (DOS) |
| [fheroes2](https://github.com/ToolAssisted-run/chimera-core-fheroes2) | Heroes of Might and Magic II (from your own game's data file, or its free demo's) |
| [TheXTech](https://github.com/ToolAssisted-run/chimera-core-thextech) | Super Mario Bros. X (SMBX 1.3) and its episodes, with an asset pack you bring |
| [OpenGMK](https://github.com/ToolAssisted-run/chimera-core-opengmk) | GameMaker 8.0 and 8.1 games, from your own game's .exe |
| [OpenSurge](https://github.com/ToolAssisted-run/chimera-core-opensurge) | Surge the Rabbit (included) and games made with the Open Surge Engine |
| [Codename Engine](https://github.com/ToolAssisted-run/chimera-core-codenameengine) | Friday Night Funkin' and its mods made for Codename Engine, with the assets you bring from Codename Engine's own release |

### Third-party cores

Made and published by other people from their own repositories, and listed here for information only. This project does not maintain or support them: report a problem with one in its own repository.

#### Emulation

| Core | Author | Systems |
| --- | --- | --- |
| [UnrealSpeccyP](https://github.com/CloakTheLurker/chimera-core-unrealspeccyp) | [CloakTheLurker](https://github.com/CloakTheLurker) | ZX Spectrum 128K (Pentagon), ZX Spectrum 48K |
| [Eden](https://github.com/mayonnaisegoodfellas/chimera-core-eden) | [mayonnaisegoodfellas](https://github.com/mayonnaisegoodfellas) | Nintendo Switch |
| [Gens-Rerecording](https://github.com/DmytroM1998/chimera-core-gens) | [DmytroM1998](https://github.com/DmytroM1998) | Mega Drive / Genesis |
| [NP2kai](https://github.com/ShinobiWannabe/chimera-core-np2kai) | [ShinobiWannabe](https://github.com/ShinobiWannabe) | NEC PC-9801 / PC-9821 (IA-32 CPU), NEC PC-9801 (286 CPU) |
| [ZX-Poly](https://github.com/CloakTheLurker/chimera-core-zxpoly) | [CloakTheLurker](https://github.com/CloakTheLurker) | ZX-Poly (four ZX Spectrum 128s on a shared 512K) |
| [AmiArcadia](https://github.com/CloakTheLurker/chimera-core-amiarcadia) | [CloakTheLurker](https://github.com/CloakTheLurker) | Emerson Arcadia 2001, Interton VC 4000, Elektor TV Games Computer |
| [Exodus](https://github.com/CloakTheLurker/chimera-repo-exodus) | [CloakTheLurker](https://github.com/CloakTheLurker) | Mega Drive / Genesis |
| [MAME 2003-Plus](https://github.com/CloakTheLurker/chimera-core-mame2003plus) | [CloakTheLurker](https://github.com/CloakTheLurker) | Arcade (MAME 2003-Plus) |
| [Minima68](https://github.com/CloakTheLurker/chimera-core-minima68) | [CloakTheLurker](https://github.com/CloakTheLurker) | Minima68 |
| [Z80 TV Game](https://github.com/CloakTheLurker/chimera-core-z80tvgame) | [CloakTheLurker](https://github.com/CloakTheLurker) | Z80 TV Game, Z80 TV Game 2 |

#### Games

| Core | Author | Games |
| --- | --- | --- |
| [SRB2](https://github.com/P-AS/chimera-core-srb2) | [P-AS](https://github.com/P-AS) | Sonic Robo Blast 2 |

</details>

## Getting a build

Chimera is published as [**nightly builds**](https://github.com/ToolAssisted-run/chimera/releases) for Windows, Linux and macOS, each for x86_64 and aarch64.

A nightly is made each day `main` changed: it is the newest commit of `main` that passed its tests. It is dated and never changed or deleted, so a movie or a bug report can name the build it used.

A build carries no cores, and Chimera never uses the network. To set it up:

1. Download a build and unpack it.

   On Windows or Linux, take x86_64 unless you know your device is ARM.

   On a Mac, take aarch64 for Apple silicon (M1 and later) and x86_64 for an Intel Mac. macOS asks before opening it the first time, because it is not signed.

2. Download the `.chimeraCore` package of each core you want, from that core's releases page (the [Cores](#cores) tables link them).

   Packages are named `<core>-<version>-x86_64.chimeraCore` or `<core>-<version>-aarch64.chimeraCore`. Take the one that matches your build, and only one.

   Most cores have no aarch64 package yet; [docs/platforms.md](docs/platforms.md) says what runs where.

3. Put the packages in the `cores` folder beside the program (on a Mac, `~/Library/Application Support/Chimera/cores`), and start Chimera.

Cores publish nightlies the same way, and never delete them. So a movie can name the exact package that recorded it and still be replayed years later.

Every build carries `BUILD.txt`, naming the commit it was built from, and `LICENSES.md`, with its terms.

**A core adds its own terms.** Some (Genesis Plus GX, Opera, Snes9x) forbid commercial use. Chimera shows a core's licence once it is in the folder.

Core packages from before each core had its own repository are kept in the [`cores`](https://github.com/ToolAssisted-run/chimera/releases/tag/cores) release, named by SHA1. Nothing is added to it any more.

## Working with an AI agent

An AI agent (Claude Code, or any program that speaks MCP) can look at your open project and, if you allow it, edit it.

Start the server from **Tools > MCP Server...**, which also shows the command that sets the agent up. It is off until you start it, you choose there which of its tools the agent may use, and nothing leaves your machine.

An agent can also work with no window, on a machine of its own. See [docs/mcp-server.md](docs/mcp-server.md).

## Building

Chimera is built with meson and Qt 6.12. Clone with `--recursive`. The repository holds no prebuilt programs and no cores.

Linux builds for Linux and cross-builds for Windows. macOS is built on a Mac ([docs/macos.md](docs/macos.md)). [docs/platforms.md](docs/platforms.md) says how each of the six builds is made and tested.

```
tools/ci-chimera.sh      # Qt 6.12 for Linux into ~/qt (aqt), then the Linux build
```

or by hand, with Qt 6.12 for Linux at `$QT`:

```
PATH="$QT/libexec:$QT/bin:$PATH" PKG_CONFIG_PATH="$QT/lib/pkgconfig" \
  meson setup build/meson-linux --prefix "$(pwd)/build" --libdir dll -Dqt_ui=enabled
meson compile -C build/meson-linux && meson install -C build/meson-linux
```

The build folder can be anywhere, inside the source tree or outside it; the witness test script looks for `build/meson-linux`.

Linux needs meson, ninja, cmake, gcc and Qt 6.12 (Core, Gui, Qml, Quick, QuickControls2). A distribution's package can [use the system's libraries](docs/platforms.md#with-the-systems-libraries-linux).

The Windows builds also need mingw-w64 (x86_64) or llvm-mingw (aarch64, `tools/fetch-llvm-mingw.sh`).

Releases build Qt themselves, without its network module (`tools/build-qt-linux.sh`, `tools/build-qt-windows.sh`). `tools/build-bundle.sh` makes the Linux and Windows bundles, and `tools/build-app-macos.sh` the Mac app.

Get at least one core before running:

```
tools/fetch-cores.sh                                # every published core -> build/Cores
<core checkout>/waterbox/build-package.sh -r $PWD   # or build one yourself
```

Run `build/meson-linux/source/ui/chimera` (with `CHIMERA_CORES_DIR=build/Cores`), then **File > New Chimera Project...** and pick a core. `--headless` runs it with no window, for a script or a test.

The end-to-end test runs with `tests/synth/run-witness.sh`.

The design log is [docs/design-principles.md](docs/design-principles.md). Building a new core is [docs/porting-a-core.md](docs/porting-a-core.md).

## Reporting a problem

Open an issue on this repository, whichever core it concerns. The issue form asks for what a fix needs.

In general, we do not fix nor report issues that are also present in the upstream cores.

What helps most:

- **Help > Report an Issue** opens the form and fills in its first lines: build, core, system, processor, memory, files and changed settings. It can also save the files worth attaching as one zip.

- **The build strings.** Help > Copy Version Info copies the frontend's and the core's versions. A frontend and a core from different days may not read each other's states, so match them before reporting a save or load problem.

- **The project file.** A `.chimeraProject` is small and names every file by hash. Attach it instead of describing it.

- **The crash files** (Windows). When Chimera or a core dies, it writes a note and a minidump (`<date> pid<N>.txt` and `.dmp`) into the `Crashes` folder of the data directory. Config > Data Directory... opens it (`%LOCALAPPDATA%\Chimera` by default).

  The sandbox also writes `minibox-diag.log` next to the program (on a Mac, in the data folder). Attach all three.

- **The core's log.** Help > Export Core Log... saves everything the core says to a file. It restarts the core so the log starts at boot. Use it again to stop, and attach the file.

## Contributing

Pull requests are welcome, from people and from people working with AI assistants.

A contribution should build, pass the end-to-end test, and stay within the project's scope.

You must have the right to submit the code under the MIT license. Anything derived from other works must respect their licenses and carry the attribution they require.

## Credits and license

**Chimera began as a fork of [BizHawk](https://github.com/TASEmulators/BizHawk).** It is under the MIT License, keeping the BizHawk team's copyright on the parts that come from BizHawk.

[LICENSE](LICENSE) has the terms. [NOTICE](NOTICE) says whose work it is and what the terms do not cover: the native libraries built from `extern/`, and why core packages carry their own licenses.

The people behind Chimera itself are in [CREDITS.md](CREDITS.md).
