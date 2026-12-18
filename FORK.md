# splitpath-kerosene: the splitpath-mods fork of Kerosene

This is a fork of [ACDevkit/Kerosene](https://github.com/ACDevkit/Kerosene). Kerosene is made by **ACDevkit and the
Kerosene contributors** ([kerosene.gg](https://kerosene.gg)), and all credit for it goes to them. Their full credits
are in the README's Credits section. The features below sit on top of upstream's `main`, and the fork is merged with
upstream from time to time. The fork renames the mod to **splitpath-kerosene** (`splitpath-kerosene.asi`,
the `splitpath-kerosene` data folder, `splitpath-kerosene-<version>-*.zip`); the credits stay upstream's. Everything here is for **story mode only**. This is not an official Kerosene release, so
please report problems with these features [on this fork](https://github.com/splitpath-mods/splitpath-kerosene/issues), not to
upstream.

## What the fork adds

**The fork is Lua.** The native menu is upstream Kerosene's code, feature for feature. What the fork adds is a Lua
scripting layer (`src/lua_api.cpp`, plus the API calls into upstream's own systems it needs) and its features as
Lua scripts in `data/scripts`.

| Feature | Where in the menu | Code |
|---|---|---|
| **Lua Scripts**: runs your own `.lua` files from `mods\splitpath-kerosene\scripts\`. It uses Lua 5.4.7 built into the `.asi` and its own API (menus, natives, entities, coroutines, on-screen drawing, keys, files, saved menu values, hotkeys you can rebind, colour pickers, sharing between scripts, per-script frame time, event callbacks, built-in controls, textures, debug helpers and a console in API 4; in API 5 splitpath-kerosene's own bodyguard squad, combat styles, driving tasks, weapon kits and World > Clear Area's sweep), sandboxed to the mod's folder, with all 6,829 natives from the newest NativeDB and editor annotations. | Main menu > Lua Scripts | `src/lua_api.cpp`, `data/lua/natives.lua`, [docs/LUA.md](docs/LUA.md) |
| **Vehicle Theft** (example script): a group of NPCs spawn nearby and steal the nearest vehicle. Each one walks up, finds it locked, smashes the window and sets off the alarm, then hotwires it and drives off. | Lua Scripts > Native Scripts > Vehicles > Vehicle Theft | `data/scripts/vehicle_theft.lua` |
| **World, vehicle and ped utilities** for area cleanup, gravity, traffic, your vehicle and nearby peds. | Lua Scripts > Native Scripts > World, Vehicles or Peds | `data/scripts/utilities.lua` |
| **Bodyguards & Peds**: random or custom-model bodyguards, random weapons, drivers that follow you or drive you around, attackers, hiring the nearest ped, and animations on your guards. Guards join upstream's squad (Spawner > Bodyguards). | Lua Scripts > Native Scripts > Peds > Bodyguards & Peds (Simple Trainer) | `data/scripts/simple_trainer.lua` |
| **Duel**: two armed NPCs fight each other, each with its own weapon loadout (kits, categories or single weapons). | Lua Scripts > Native Scripts > Peds > Duel | `data/scripts/duel.lua` |
| **NPC weapon kits**: the scripts' peds are given their weapons through the game's inventory (`util.arm_ped`), so they don't spawn unarmed. The native menu keeps upstream's loadouts. | `util.arm_ped`, `peds.weapon_kits()` | `src/weapons.cpp` |
| **Police Traffic**: more patrol cars in ordinary traffic. | Lua Scripts > Native Scripts > World > Police Traffic | `data/scripts/police_traffic.lua` |
| **Emergency Services**: call police, SWAT, paramedics, firefighters, the military or the coast guard to you or your waypoint, and the game's own dispatch. | Lua Scripts > Native Scripts > World > Emergency Services | `data/scripts/emergency_services.lua` |
| **Increased Mass** and **Mass Strength**: a ramming mode. Your car can't be wrecked, sticks to the road, and shoves every vehicle it touches with your speed × 3.5 (× 0.5 to × 4) without slowing down. | Lua Scripts > Native Scripts > Vehicles > Increased Mass | `data/scripts/increased_mass.lua` |

The native menu is upstream Kerosene's, renamed: every fork feature above is a script, so it can be stopped,
edited and reloaded like any other, and upstream merges stay clean.

## Building

Build it the same way as upstream (`build.bat`, see the README). Lua's C sources in `third_party/lua` are compiled
as C++ (`/TP`), so a Lua error unwinds through splitpath-kerosene's code like any other exception. Copy
`data/scripts` and `data/lua` into `mods\splitpath-kerosene\` next to the `.asi`.

## Credits

- **Kerosene**: ACDevkit and the Kerosene contributors (MIT, `LICENSE`). splitpath-kerosene is their Kerosene, renamed,
  with the features above added.
- **Lua 5.4.7**: Lua.org, PUC-Rio (MIT, `third_party/lua/LICENSE.txt`).
- **Increased Mass** follows the behaviour of MenyooSP's `set_vehicle_heavy_mass_tick` by MAFINS and the Menyoo
  contributors ([MAFINS/MenyooSP](https://github.com/MAFINS/MenyooSP), GPL-3.0). It is written again for this
  game's natives; none of Menyoo's code is included.
- The **Bodyguards & Peds** page has the feature set of Simple Trainer's bodyguard and ped menus.
  It is an independent
  rewrite: no code from that project is included, and it is not affiliated with this fork.
- GTA VI natives and task names: [VISE](https://github.com/letilav0/VISE) by letilav0 (MIT) and SixNG by holdmysocks
  (the game's enum names), both already credited upstream (see `release/THIRD-PARTY.txt`).

The fork is MIT-licensed, the same as upstream.
