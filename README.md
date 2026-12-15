# splitpath-kerosene v0.11.0-alpha (splitpath-mods fork)

> **splitpath-kerosene is the [splitpath-mods](https://github.com/splitpath-mods) fork of [Kerosene](https://github.com/ACDevkit/Kerosene).**
> Kerosene is made by **ACDevkit and the Kerosene contributors** ([kerosene.gg](https://kerosene.gg)), and all credit for it
> goes to them. This fork renames the mod to splitpath-kerosene and adds [a few features](#what-this-fork-adds) on top of
> upstream's `main`. The rest of this README is upstream's, with the mod's name and file names changed to the fork's; the
> credits are upstream's, word for word. This is **not an official Kerosene release**: please report problems with the
> fork [here](https://github.com/splitpath-mods/splitpath-kerosene/issues), not to upstream.

<p align="center">
  <img src="art/splitpath-kerosene-banner.png" alt="splitpath-kerosene" width="70%">
</p>

<p align="center">
  <img src="art/portwatch/gallery-1.png" alt="splitpath-kerosene menu: main menu, Player and Menu Settings" width="100%">
  <img src="art/portwatch/gallery-2.png" alt="splitpath-kerosene menu: Bodyguards &amp; Peds, NPC Duel and Protection &amp; Repair" width="100%">
  <img src="art/portwatch/gallery-3.png" alt="splitpath-kerosene menu: Lua Scripts and Police Traffic" width="100%">
</p>

<p align="center">
  <a href="https://www.youtube.com/watch?v=_8GTZNQ_laI"><b>▶ Watch the Kerosene 0.9.0 showcase</b></a>
</p>

A story-mode menu for **GTA VI** (Xbox Series build **1.0.2.1**) running under **VIctory**, **foxhound**, **darner**,
**larp** (CNF, and its forks: GIMZZY's build, larp-amd, Nerr, MiniXS, LarpCity, bandaid), **Ocean Drive** or **Vodka**,
built on the **ViceHook** SDK. Offline only.

**[Download the latest splitpath-kerosene release](https://github.com/splitpath-mods/splitpath-kerosene/releases)** · **Source:** [github.com/splitpath-mods/splitpath-kerosene](https://github.com/splitpath-mods/splitpath-kerosene)

**Original Kerosene** by ACDevkit and the Kerosene contributors: [kerosene.gg](https://kerosene.gg) · [GitHub](https://github.com/ACDevkit/Kerosene) (mirror: [git.kerosene.gg/ACDevKit/Kerosene](https://git.kerosene.gg/ACDevKit/Kerosene))

**Kerosene community (upstream):** [Discord](https://discord.gg/sDN7XhsYy7) · [Fluxer](https://fluxer.gg/FzUNNmdM) · [YouTube](https://www.youtube.com/@GetKerosene) · [X](https://x.com/KEROSENEGG)

| Your build | You download |
|---|---|
| **VIctory**, **foxhound**, **Ocean Drive**, **darner** | [`splitpath-kerosene-<version>-victory-darner.zip`](https://github.com/splitpath-mods/splitpath-kerosene/releases) |
| **larp** (CNF) and its forks: GIMZZY's build, **larp-amd**, **Nerr**, **MiniXS**, LarpCity, **bandaid**; also **Vodka** | `splitpath-kerosene-<version>-larp.zip` from [the releases page](https://github.com/splitpath-mods/splitpath-kerosene/releases) |

Not sure? Download either one and run `install.bat`: it finds your game and tells you if it's the wrong zip.

## New in 0.11.0

**Become anyone and keep the story, outfits that come back 1:1, any menu row on a key, Auto Drive, Super Jump, Heat,
and the menu in eight languages.**

- **Wear Their Look:** look like any character while staying Jason or Lucia, so missions, the phone and shops keep
  working; **Restore Original Character** always brings you back exactly as you were. A model you become fights like
  your character, and **Phone Guard** stops the Contacts crash.
- **Outfits 1:1:** saved outfits come back piece for piece in about a second, 15 slots and more; all 6,311 wardrobe
  pieces are named and in the right lists, plus Extra Pieces and Jason's and Lucia's mission looks.
- **Key Bindings:** any key, a combination like Alt+E or two pad buttons run any menu row with the menu closed. Every
  hotkey can be a pad combo, and ViceHook's Reload Plugins can leave Insert.
- **Remember Options:** your switches, numbers and lists come back every time you play.
- **Player:** Heat (end the police search after a chase), Fast Health Regeneration, Armour Vest, Super Jump up to 50 m.
- **Vehicles:** Auto Drive to the waypoint or any place, Grip, Vehicle Jump, a Police Siren on any car or bike.
- **Languages:** French, German, Latin American Spanish, Brazilian Portuguese, Russian and Turkish join English and
  Chinese, with the game's own names for clothing, vehicles and weapons.
- **Also:** a reorganized menu (11 upstream pages plus Lua Scripts), an update check, NEW tags, a Christmas banner.

Every change, with credits, is in the [changelog](CHANGELOG.md).

## What this fork adds

Everything here is story mode only, like splitpath-kerosene. For details, menu paths and credits, see [FORK.md](FORK.md).

- **Lua Scripts** (main menu): runs your own `.lua` files from `mods\splitpath-kerosene\scripts\`. Lua 5.4.7 is built in,
  with its own API for menus, natives, entities and coroutines. Docs: [docs/LUA.md](docs/LUA.md).
- **Lua Scripts > Native Scripts** groups vehicle theft, nearby traffic, your vehicle, nearby peds and world controls
  by category. **Manage Scripts** has the switches, hotkeys, console and frame times for each script.
- **Bodyguards & Peds (Simple Trainer)** (Spawner): random or custom bodyguards, random weapons, drivers that follow
  you or drive you, attackers, spawned or saved peds hired as bodyguards, and animations on your guards.
- **Duel** (Spawner > Bodyguards & Peds): two armed NPCs fight each other, each with its own weapon loadout.
- **NPC weapon kits**: spawned and hired peds are armed through the game's inventory, so they no longer spawn unarmed.
- **Police Traffic** (World > Traffic & Peds): more patrol cars in ordinary traffic.
- **Increased Mass** and **Mass Strength** (Vehicle > Protection & Repair): a ramming mode in the style of Menyoo's.

**Why Lua scripts?** The mod is C++, so every change to it needs a compiler, a rebuild and a new `.asi`. Lua scripts
don't:

- **Instant changes:** edit a script, press **Reload Running Scripts**, and it's in the game without a restart.
- **No compiler:** a text editor is enough, with autocomplete for the API and every native.
- **The whole game:** all 6,829 natives are there, so a script doesn't wait for a C++ feature.
- **Easy to share:** a feature is one `.lua` file you drop in `scripts\`.
- **Safe:** sandboxed to the mod's folder; an error stops only that script, and a stuck one is stopped after 2 seconds.

More in [docs/LUA.md](docs/LUA.md#why-a-lua-layer).

**Getting it:** download splitpath-kerosene from [the releases page](https://github.com/splitpath-mods/splitpath-kerosene/releases). Upstream's official Kerosene
releases on kerosene.gg **don't** include these features. Or build it from this repository (see [Building from source](#building-from-source)): put
`build\splitpath-kerosene.asi` in your mods folder and copy the `data` folder's contents into `mods\splitpath-kerosene\`, the same way
the release zips are laid out. `release.bat` builds both zips with the fork's files included.

## Install

1. Download the zip for your build (the table at the top) from [the releases page](https://github.com/splitpath-mods/splitpath-kerosene/releases).
2. Extract it and double-click **`install.bat`**: **[1]** finds your game, or **[2]** drag in the file you start the
   game with. It backs up what it replaces, needs no admin rights and nothing from the internet.
3. Start the game and press the menu key:

| Emulator | Menu key |
|---|---|
| VIctory, foxhound, Ocean Drive | **F7** |
| darner | **F6** |
| larp, GIMZZY's build, larp-amd, LarpCity, MiniXS, bandaid, Vodka | **F4** |
| Nerr | **F5** |
| Any, on a pad | **RB + d-pad left** (R1 + left) |

**Updating:** close the game and double-click **`update.bat`** (in the zip and in your `splitpath-kerosene` folder). It finds
every copy, checks the download against the release's SHA-256 list and keeps your settings. Installing by hand, per
emulator, uninstalling and troubleshooting: [release/INSTALL.txt](release/INSTALL.txt) (larp and its forks:
[release/INSTALL-larp.txt](release/INSTALL-larp.txt)), also in each zip. Keep only **one** copy of splitpath-kerosene in the mods
folder. Linux: a user runs it on larp under Wine/Proton (install into larp's folder inside its Wine prefix).

## Features

- **Player:** God Mode, health regeneration, armour, No Ragdoll, Run Speed up to 5x, Super Jump, Unlimited Focus,
  invisibility, wanted level (6 stars, lock), Heat, Criminal Profile and Relationship, Noclip, First Person, cash and
  BuckMe (with locks)
- **Model Changer:** become any of 2,535 peds (310 animals, with controls to attack, jump, call and fly), Wear Their
  Look, Play as / Copy Nearest NPC, Saved NPCs, Saved Character Looks
- **Wardrobe:** the game's whole 6,311-piece catalog for Jason, Lucia and any ped, outfits 1:1, Character Looks, Take
  Off Everything, Body Shape (EXP)
- **Weapons:** every weapon by name, infinite ammo, explosive / incendiary rounds, one-hit kills, Loadouts
- **Vehicles:** all 327 models plus 20 police and service versions, repair and performance, custom paint, nitrous,
  Police Siren, Auto Drive, Grip, Vehicle Jump, fuel and keys, no trackers
- **Spawner:** vehicles, peds and bodyguards that follow you and fight for you
- **Teleport:** waypoint, undo, saved spots, 1,414 named places, coordinates; always lands on the ground
- **World:** time and every weather type, Clear Area, Reveal Map, traffic and ped density, riots, gravity
- **Director tools:** freecam, Ghost Observer, Clean Recording Mode, slow motion, speedometer, ESP and minimap blips,
  1,424 animations, NPC Inspector
- **Menu:** Remember Options, Key Bindings, hotkeys on keyboard or pad, 8 languages, custom themes, addons

Every feature, with its status, is in [docs/FEATURES.md](docs/FEATURES.md).

**Badges:** no badge = checked in the game; **EXP** = built on natives not yet confirmed in game (Settings >
Experimental Options locks them); **N/A** = no native for it in 1.0.2.1 yet (the row names the alternative).
*Settings > Advanced > Diagnostics* checks the natives live.

## Languages

English (default), 简体中文 (by [xuanwoa](https://github.com/xuanwoa)), Français, Deutsch, Español (Latinoamérica),
Português (Brasil), Русский and Türkçe: **Settings > Language**, then reload the plugins (saved as `language=fr-FR` and
so on in `splitpath-kerosene\settings.ini`). Clothing, vehicle and weapon names are the game's own in each of its languages;
anything not translated yet shows in English. To translate: [docs/TRANSLATING.md](docs/TRANSLATING.md).

## Controls

| | Keyboard | Pad (Xbox / PlayStation) |
|---|---|---|
| Open / close | F7 / F6 / F4 / F5 (see Install)* | RB + d-pad left (R1 + left)* |
| Move / change value | Arrows (or Num 8 2 4 6) | d-pad |
| Select / Back | Enter (Num 5) / Backspace or - (Num 0) | A / B (cross / circle) |
| Ghost Observer / Noclip / First Person / Clean recording | F9 / F11 / F5 / F8 under VIctory* | two buttons you pick* |
| Any row of the menu (Key Bindings) | a key or combination you pick | two buttons you pick |
| Noclip, freecam | WASD, Space/E up, Ctrl/Q down, Shift fast, Alt slow | sticks, triggers |

\* Change them in **Settings > Hotkeys** (press a row, then the key, or hold one pad button and press another; Esc
gives it no key). The automatic keys avoid each emulator's own; the full list is in
[release/INSTALL.txt](release/INSTALL.txt). Xbox, PlayStation and Switch Pro pads work over USB or Bluetooth with nothing
to install, and WASD still drives while the menu is open.

## Addons

Other plugins can add pages under **Addons**: drop the addon's `.asi` next to `splitpath-kerosene.asi`. Each can be switched off
in Settings > Advanced > Addon Settings, and one that keeps crashing is switched off for you. Only install addons you
trust. Making one takes a single C header and two functions: [docs/ADDONS.md](docs/ADDONS.md) and the examples in
`examples\` (addon API by [NaVAWU](https://github.com/NaVAWU), [pull request #30](https://github.com/ACDevkit/Kerosene/pull/30)).

## Known limits (alpha)

Liveries and part upgrades, playing a single animation clip and skipping a mission have no native in 1.0.2.1 yet. While
you play as another model the story can't find Jason or Lucia (use Wear Their Look instead). Cash is for build 1.0.2.1
only. The full list, with reasons: [docs/KNOWN-LIMITS.md](docs/KNOWN-LIMITS.md).

## Building from source

Install Visual Studio 2022+ (or the Build Tools) with **Desktop development with C++** and double-click `build.bat`: it
writes `build\splitpath-kerosene.asi`. `release.bat` also makes the two zips and their SHA-256 list in `dist\`. Details, the code
layout and the research notes: [docs/DEVELOPING.md](docs/DEVELOPING.md).

**Fork:** `build.bat` also compiles Lua's C sources in `third_party\lua` as C++ (`/TP`), so a Lua error unwinds
through splitpath-kerosene's code like any other exception. There's nothing extra to install.

## Credits

- [ViceHook](https://github.com/0x000NULL/vicehook) (MIT): the script hook Kerosene runs on (the zip's build is the
  [`larp-support`](https://github.com/ACDevkit/vicehook/tree/larp-support) branch). ScriptHook VI's GTA VI NativeDB
  (CC BY 4.0): native names. ViceViewerVI / OpenVI-CE name list (MIT): model names. vicerpf: the data scripts' archive
  tool. [GTA VI Landmarks Data](https://map.gtadb.org) (CC BY 4.0) by gtadb.org and contributors: the positions in
  `locations.txt` (reformatted, regions and categories added).
- Code and pull requests: [xuanwoa](https://github.com/xuanwoa) (#15, the translation system and Chinese),
  [wangziyi12939](https://github.com/wangziyi12939) (#15, CJK wrapping), [NaVAWU](https://github.com/NaVAWU) (#30, addons),
  [woxa99](https://github.com/woxa99) (#20, Vodka, Play as Nearest NPC, Saved Character Looks, Add Cash from $0),
  [Gamen0ut](https://github.com/Gamen0ut) (#54-#59, #62, #67, #70-#72, #109: fuel and keys, Criminal Profile, Focus,
  Relationship, Wanted Level, locks, Remember Options, Heat, Super Jump, Police Siren, Grip, Vehicle Jump, Key Bindings),
  [SixEyedVixen](https://github.com/SixEyedVixen) (#68, health regeneration and armour),
  [akarakalp](https://github.com/akarakalp) (#94, #92, #51: Auto Drive, hotkeys, Turkish), [urattems](https://github.com/urattems)
  (#80, French), Guilherme (#73, Brazilian Portuguese), [lixiangwuxian](https://github.com/lixiangwuxian) (#35,
  Criminal Profile), [Kyuhl](https://github.com/Kyuhl) (#48, Reveal Map), [Marek-Codex](https://github.com/Marek-Codex)
  (#49, #23: larp keys, Vehicle Mods), [lemonteaau](https://github.com/lemonteaau) (#16, No Ragdoll),
  [dschmidt10](https://github.com/dschmidt10) (#26, Character Looks), [nvianin](https://github.com/nvianin) (#1, wardrobe
  for any ped), [arcalone](https://github.com/arcalone) (#13, Take Off Everything).
- Reports and ideas: [BrianFinch-1](https://github.com/BrianFinch-1) (#75), [Shametal](https://github.com/Shametal) (#25),
  [IAmZT90](https://github.com/IAmZT90) (#76), [xiaomingwa](https://github.com/xiaomingwa) (#89),
  [kleokaye-del](https://github.com/kleokaye-del) (#40), [0x4D6174](https://github.com/0x4D6174) and
  [joe85](https://github.com/joe85) (#41), [gtxyy](https://github.com/gtxyy) (#77, #78), TreehunterAPP (Discord), a
  Fluxer community user (the Reload Plugins key).
- Research (no code taken unless noted): [Modmee Character Editor](https://github.com/Modmee/modmee-character-editor)
  (GPL-3.0-or-later, used with permission; KLVS and Z-ROX's research) for Body Shape; SixNG by holdmysocks (body-control
  names); the [Protagonist Swap Mod](https://github.com/Sweet-Victory/protagonist-swap-mod) by Sweet-Victory; VISE by
  letilav0 and [KillianG/gta6-mod-sdk](https://github.com/KillianG/gta6-mod-sdk) (MIT); [VIper](https://github.com/viper-community/viper);
  [DurtyFree's GTA VI data dumps](https://github.com/DurtyFree/gta-vi-data-dumps); worldsmith by worldsmithh;
  [first-person-native](https://github.com/ChuangHoward902/first-person-native) (MIT); [openrage](https://github.com/ragetools/openrage)
  (MIT); [oakboat/gta6master](https://github.com/oakboat/gta6master) (MIT); and the emulators' own sources (LarpCity,
  larp-amd, MiniXS, Vodka, larp-dilih, foxhound, kilo-nvidia, darner, Ocean Drive).

Each finding was checked against the game exe, and Kerosene's code is its own; `release\THIRD-PARTY.txt` has the
details and licences. Not affiliated with Rockstar Games or Take-Two. Story mode only; Kerosene never touches online
play. This repository contains no game files: the scripts in `tools/` read your own copy.

### Fork credits

The splitpath-mods fork is built entirely on the work credited above, by ACDevkit and the Kerosene contributors. In addition:

- [Lua 5.4.7](https://www.lua.org) by Lua.org, PUC-Rio (MIT): built into the `.asi` for Lua Scripts (`third_party/lua`).
- [MenyooSP](https://github.com/MAFINS/MenyooSP) by MAFINS and the Menyoo contributors (GPL-3.0): Increased Mass follows
  the behaviour of its `set_vehicle_heavy_mass_tick`. It's written again for this game's natives, and no Menyoo code is included.
- Simple Trainer: the Bodyguards & Peds page has the feature set of its bodyguard and ped menus. It's an independent rewrite.

VISE by letilav0 and SixNG by holdmysocks are credited above for their research. MenyooSP and Simple Trainer
are independent projects. This fork includes no code from either.

## Licence

Kerosene is MIT-licensed (`LICENSE`), copyright (c) 2026 ACDevkit and the Kerosene contributors. The official source is
[github.com/ACDevkit/Kerosene](https://github.com/ACDevkit/Kerosene) (mirrored at [git.kerosene.gg/ACDevKit/Kerosene](https://git.kerosene.gg/ACDevKit/Kerosene)) and the official site is [kerosene.gg](https://kerosene.gg).
Forks and rebuilds are welcome under the MIT terms: keep the copyright and permission notice in `LICENSE`, and keep the
third-party credits above and in `release\THIRD-PARTY.txt`, which carry their own terms (the NativeDB and the landmarks
data need attribution under CC BY 4.0). Third-party parts keep their own licences.

**Fork:** splitpath-kerosene, the splitpath-mods fork, is released under the same MIT licence. `LICENSE` is unchanged and still names
ACDevkit and the Kerosene contributors, and the fork's changes are offered under those same terms. The official
Kerosene source and site are still the ones linked above.
