# splitpath-kerosene Lua scripts

splitpath-kerosene runs your own `.lua` scripts, in story mode. A script adds its own page to the menu, calls the game's natives,
spawns peds and vehicles and runs code every frame. Edit a script, press **Reload Scripts**, and the change is in
the game: no Visual Studio, no rebuilding splitpath-kerosene.

The API (`menu`, `util`, `entities`, `players`, `memory`, `v3`) is splitpath-kerosene's own, and offline only: there are
no other players, and nothing here touches the network.

## Why a Lua layer

splitpath-kerosene itself is C++, and every change to it means Visual Studio, a rebuild and a new `.asi`. The Lua layer
is there so that most new features don't have to go through that:

- **Fast to try things.** Edit a script, press **Reload Scripts**, and the change is in the game a moment later,
  without restarting it. Timings and flags can be rows on the script's own page, so you can tune them while you play.
- **No compiler needed.** A text editor is enough to write a script. The annotations in `lua\types\` give your editor
  autocomplete and argument types for the API and every native.
- **The whole game is reachable.** All 6,829 natives are in `natives.lua`, and `util.native` binds one that isn't there
  yet, so a script can do what the game can do without waiting for a C++ feature.
- **Easy to share.** A feature is one `.lua` file: drop it in `scripts\` and it shows up in the menu. Scripts only use
  the API, not the mod's internals, and `util.api_version` tells a script which API it is running on, so a script
  can keep working across updates of the mod.
- **Safe by default.** Scripts run in a sandbox: they can only reach files in the mod's folder and can't run programs.
  An error stops only that script (or only that callback) and is written to `ViceHook.log`. A script that doesn't
  yield for 2 seconds is stopped, so it can't freeze the game.
- **Each script on its own.** Every script has its own Lua state, its own switch, hotkeys, console and frame time
  under **Manage Scripts**, and can be started or stopped without touching the others.

The C++ side stays the place for things that need hooks or memory work, and for anything every user should have
without installing a script.

## Using scripts

- Put `.lua` files in `mods\splitpath-kerosene\scripts\`.
- Open **Lua Scripts > Native Scripts** to browse **Vehicles**, **Peds**, **Player** and **World**. A script can also have
  its own page directly under **Lua Scripts**.
- Use **Lua Scripts > Manage Scripts** to start or stop a script and find its hotkeys, console and frame time.
- Scripts that are running when the game closes start again the next time it runs (the list is in `scripts\running.txt`).
  The first time, splitpath-kerosene starts the scripts it ships with (`vehicle_theft`, `utilities`, `simple_trainer`,
  `duel`, `increased_mass`, `police_traffic`,
  `vehicle_controls`, `powers`, `area_effects` and `emergency_services`). A bundled script that an update adds starts once by itself
  (`scripts\bundled.txt` lists the ones already offered); stop it in Manage Scripts and it stays stopped.
- **Lua Scripts > Reload Scripts** loads every running script again from its file and starts any `.lua` file
  added to the folder since the scripts last loaded, without restarting the game (scripts you stopped stay stopped). A
  file that was already there when the mod loaded (a game start or an Insert reload) and isn't running counts as
  stopped: start it once in Manage Scripts and it starts by itself from then on. **Open Scripts Folder**
  next to it opens `scripts\` in Explorer. **Manage Scripts > Reload Running Scripts** reloads only the running ones.
- An error is written to `ViceHook.log` with a stack trace, shown in the corner, and shown as **Last Error** under the
  script. An error in a menu callback or a thread stops only that callback. An error in the script's main body stops the
  script.
- A script that runs 2 seconds without `util.yield()` is stopped, so a loop that forgets to yield can't freeze the game.
- **Turn Everything Off** (Settings) stops every script.

The fork's own features are all scripts; the native menu has upstream Kerosene's features only.

| Native Scripts page | Script |
|---|---|
| **Vehicles > Vehicle Theft** (its **How They Steal > Debug Log** writes progress to `ViceHook.log`) | `vehicle_theft.lua` |
| **Vehicles > Increased Mass** (and Mass Strength) | `increased_mass.lua` |
| **Peds > Bodyguards & Peds (Simple Trainer)**: random or custom guards, random weapons, drivers, attackers, hiring the nearest ped, animations on guards | `simple_trainer.lua` |
| **Peds > Duel** | `duel.lua` |
| **World > Police Traffic** | `police_traffic.lua` |
| **Vehicles > Vehicle Controls**: doors, windows, locks, lights, engine, tyres, launches, your last car | `vehicle_controls.lua` |
| **World > Area Effects**: vehicles and people within a radius (repair, wreck, launch, levitate, dancing vehicles, riots...) | `area_effects.lua` |
| **World > Emergency Services**: call police, SWAT, paramedics, firefighters, the military or the coast guard; the game's own dispatch | `emergency_services.lua` |
| **Player > Powers**: custom max health, health readout, the Force (Num 9 / Num 6 / Num 8) | `powers.lua` |
| **Vehicles > My Vehicle**, **Peds > Nearby Peds** and the **World** controls (Clear Area, Gravity...) | `utilities.lua` |

**Updating an older installation.** Keep your existing `scripts\running.txt` and replace the previous utilities
script's entry with `utilities` if it was enabled. Remove the previous copy of that script and rename its file
in `scripts\state` to `utilities.ini` to retain bindings. In `vehicle_theft.ini` change the old parenthesized
page title before the slash in hotkey keys to `Vehicle Theft`. Subpage keys stay the same. Skipping these
steps leaves the old bindings in the previous files or under the old keys.

### How vehicle theft works in story mode

- `TASK_ENTER_VEHICLE(ped, vehicle, timeout, seat, speed, flags)`: `timeout` must be `-1` or above 0, because `0`
  ends the task at once. `seat` `-1` is the driver and `-2` is any seat. Flag `8` pulls out whoever is in it, `1`
  resumes after a bump, and `16` warps the ped in.
- The game's enter task has smash-window, forced-entry and hotwire steps. It only uses them on a car with lock
  state `7`, "locked but can be damaged" (`VEHICLE.SET_VEHICLE_DOORS_LOCKED(car, 7)`). An unlocked car (`1`) just
  has its door opened.
- States `5`, `7` and `20` also set the immobilizer. `VEHICLE._0xE0EF4FFB6A7C23C7(car, false)` and
  `VEHICLE._0xEF7185CF3B34C7C6(car, false)` clear it, which is what No Key Needed does.

## How a script runs

Every part of a script runs as a coroutine on splitpath-kerosene's UI fiber, once a frame. This includes the main body, each menu
callback, each `util.create_thread` and each tick handler. `util.yield(ms)` gives the frame back, and the coroutine
carries on after `ms` milliseconds (`0` or nothing means the next frame). Anything that waits for the game, such as
spawning, runs on splitpath-kerosene's worker fiber; the coroutine waits for it and gets the result.

```lua
util.require_natives()

local root = menu.my_root()
menu.set_menu_name(root, "My Script")

menu.action(root, "Spawn a Car", {}, "One in front of you.", function()
    local me = players.user_ped()
    local car = entities.create_vehicle("sandking_4dr", entities.get_offset(me, 0, 6, 0), entities.get_heading(me))
    if car then util.toast("Here it is") end
end)

menu.toggle_loop(root, "Slow Motion While Aiming", {}, "", function()
    MISC.SET_TIME_SCALE(PLAYER.IS_PLAYER_FREE_AIMING(players.user()) and 0.3 or 1.0)
end, function()
    MISC.SET_TIME_SCALE(1.0)
end)
```

## Natives

`util.require_natives()` loads `splitpath-kerosene\lua\natives.lua`: all 6,829 natives of the game, by namespace
(`TASK.TASK_ENTER_VEHICLE(ped, car, -1, -1, 2.0, 9)`). They come from the newest GTA VI NativeDB of ScriptHook VI
(CC BY 4.0, `third_party/nativedb`), which names 2,258 of them: 205 more than the ViceHook SDK's `natives.h`. A native
that was renamed keeps its old `_0x<id>` name too, so older scripts still work (`VEHICLE._0xE0EF4FFB6A7C23C7` and
its new name are the same function). How values cross over:

| In `natives.h` | In Lua |
|---|---|
| `Entity` (ped, vehicle, object) | an entity value, or `nil` for none. The same entity is always the same value, so `==` works and it can be a table key |
| `Vector3` | a `v3` (any table with `x`, `y`, `z` works as an argument) |
| `BOOL` | `true` / `false` (a number works as an argument) |
| `int`, `Hash` | an integer. A `Hash` argument can be a string, which is hashed with `util.joaat` |
| `float` | a number |
| `Any` | an integer (a raw cell). A string is passed as a pointer to its text, and a `memory.alloc` block as its address |
| several cells (6 natives) | a table of integers, one per cell |

Most names come from code layout and have not been checked in game. `util.native_info(fn)` says how sure a name is:
`util.native_info(ENTITY.GET_ENTITY_SPEED)` is `{name, id, args, ret, confidence, present}`, where `confidence` is
`verified-*` (checked in game), `corroborated` or `inferred-*` (named from code layout), `guide`, `scout-high` or
`vi-natives` (a third-party name, unchecked) or `unnamed`, and `present` says whether the running game has it. A native that isn't in the running game raises an error instead of being called, and one that
crashes raises an error instead of taking the game down. Arguments that are missing count as `0`.

`util.native(id, args, ret)` binds a native that `natives.lua` doesn't have. `args` holds one letter per argument and
`ret` one letter for the result: `E` entity, `V` vector, `i` int, `u` Hash, `b` BOOL, `f` float, `a` Any, and `v` (no
result), or `c1` to `c16` for that many raw cells. For example, `local f = util.native(0x6C660BB25792A0F9, "Eb", "V")` binds the native with that id. After
NativeDB updates, put the new `native_table_full.json` in `third_party/nativedb` and run `python tools/gen_lua_natives.py`.

## API

### menu

Every function that adds a row takes `parent, name, command_names, help` first. `command_names` is accepted for
compatibility and ignored, because splitpath-kerosene has no command box. A row's function returns a reference to it.

| Function | |
|---|---|
| `menu.my_root()` | The script's page |
| `menu.category(name)` | A parent under Native Scripts. Use `"Vehicles"`, `"Peds"`, `"World"`, `"Player"` or `"Misc"`. |
| `menu.list(parent, name, cmds, help)` | A sub-page; use its reference as a parent |
| `menu.action(parent, name, cmds, help, on_click)` | |
| `menu.toggle(parent, name, cmds, help, on_change(on), default_on)` | |
| `menu.toggle_loop(parent, name, cmds, help, on_tick, on_stop)` | `on_tick` runs every frame while it's on; returning `false` switches it off |
| `menu.slider(parent, name, cmds, help, min, max, default, step, on_change(value))` | Integers |
| `menu.slider_float(parent, name, cmds, help, min, max, default, step, on_change(value))` | In hundredths: `0, 500, 150` is 0.00 to 5.00, starting at 1.50 |
| `menu.list_select(parent, name, cmds, help, options, default, on_change(value))` | `options`: names (the value is the position, from 1), or `{value, "name"}` pairs |
| `menu.text_input(parent, name, cmds, help, on_change(text), default)` | |
| `menu.divider(parent, name)` | A heading |
| `menu.readonly(parent, name, value)` | A line with a value on the right |
| `menu.colour(parent, name, cmds, help, default, transparency, on_change(colour))` | Opens red, green, blue (and opacity, unless `transparency` is `false`) sliders and a hex box. The colour is `{r, g, b, a}` from 0 to 1, which `directx` takes as it is. `menu.color` is the same |
| `menu.get_value(ref)`, `menu.set_value(ref, value)` | `set_value` on a toggle runs its `on_change` |
| `menu.persist(ref [, key])` | Saves the row's value and puts it back the next time the script makes the row, running `on_change` if it differs. For toggles, sliders, `list_select`, `text_input` and colours. `key` is the name it's saved under (default `Page/Label`); returns `ref` |
| `menu.set_hotkey(ref, key)`, `menu.get_hotkey(ref)` | The script's key for an action (runs it) or a toggle (flips it): `"F6"`, `"Ctrl+F7"`. `nil` removes it. Players can change it (see below) |
| `menu.set_menu_name(ref, name)` | On `menu.my_root()`, it names the script's page |
| `menu.set_help_text(ref, help)`, `menu.set_visible(ref, bool)`, `menu.delete(ref)` | |
| `menu.is_open()` | |

**Shared categories.** Use `local cars = menu.category("Vehicles")` in place of `menu.my_root()` to put rows
directly in **Vehicles**. Use `menu.list(cars, "My Garage", {}, "")` to group related controls there.
Repeated calls return the same parent in your script. Category names are fixed and case-sensitive. Each category
counts as one of your 64 pages and accepts up to 400 rows per script. References, callbacks, saved values and
keys belong to your script. Stopping it removes only its contributions. Empty categories are hidden. A script
using categories can still add rows to its own root to display both.

**Saved values and hotkeys.** `menu.persist` values, and keys set in a script's **Hotkeys** page, are kept in
`scripts\state\<script>.ini`. Each running script in **Manage Scripts** has a **Hotkeys** page listing its actions and
toggles: press one, then the key you want (F1-F12, Home, End, Page Up/Down, Delete, numpad * / - +, Scroll Lock or
Pause). Esc cancels, and Right clears it. A key the emulator or one of splitpath-kerosene's own hotkeys uses is refused.
The **Frame Time** line under a running script shows how long its Lua takes each frame.

### Built-in menu controls

`menu.ref_by_path(path)` returns a negative handle or `nil`. Use the exact English labels below, joined by
`>`. `Vehicles` also works for `Vehicle Options`. These paths stay the same when the menu moves: since 0.11.0 the
rows live on the **Vehicle** and **Player** sub-pages (Vehicle > Protection & Repair, Performance, Fuel & Keys;
Player > Health & Abilities, Movement, Wanted Level), and each path is mapped to its row's new place. The new paths
(for example `Vehicle>Protection & Repair>Increased Mass`) work too. The lookup follows static links without opening
a page or running a rebuild. It checks the path again on each use.

```lua
local mass = menu.ref_by_path("Vehicles>Increased Mass")
if mass and not menu.get_value(mass) then menu.set_value(mass, true) end
local repair = menu.ref_by_path("Vehicles>Instant Repair")
if repair then menu.trigger(repair) end
```

`menu.trigger(handle)` runs an action or flips a toggle. `menu.get_value(handle)` and
`menu.set_value(handle, value)` use booleans, integers, floats in displayed units (Run Speed is `2.5` for
2.5x) and list positions starting at 1. Changes run the row's usual callback once. Invalid handles, wrong
operations and out-of-range values raise errors. Lua Scripts, settings, unload/reload, key capture, text entry,
experimental and dynamic pages are excluded. Only the following rows are available.

| Page | Rows |
|---|---|
| Vehicle Options | Increased Mass, Mass Strength, Auto Repair, Infinite Fuel, Indestructible, Engine Power, Top Speed Boost, Instant Repair, Fix Tyres, Refuel, Max Performance, Speed Boost, Stop, Flip Upright |
| Vehicle Options>Speedometer | Show Speedometer, Units, Position, Reset Peak Speed |
| Player | God Mode, Heal & Restore Vitals, Never Wanted, Unlimited Stamina, Unlimited Focus, Refill Focus, No Ragdoll, Run Speed, Invisible, Police Ignore You, Everyone Ignores You, Freeze Player |
| Player>Wanted Level | Stars, Clear Wanted Level, Set Wanted Level |

### util

| Function | |
|---|---|
| `util.yield(ms)`, `util.yield_once()` | Give the frame back |
| `util.create_thread(fn, ...)` | Run `fn` as its own coroutine |
| `util.create_tick_handler(fn)` | `fn` every frame until it returns `false` |
| `util.on_stop(fn)` | Runs when the script stops, to clean up. It can't yield |
| `util.stop_script()` | |
| `util.require_natives()`, `util.native(id, args, ret)` | See [Natives](#natives) |
| `util.toast(...)`, `util.log(...)` | A corner message; a line in `ViceHook.log`. `print` goes to the log too |
| `util.joaat(text)` | The game's 32-bit name hash |
| `util.model_key(name)` | The game's 64-bit model key, for spawning |
| `util.models("peds" \| "vehicles")` | splitpath-kerosene's model lists: `{name, category, key, state}` each. `state` is 1 if the game takes the model, -1 if it doesn't, 0 if not checked yet |
| `util.is_ped_model(model)`, `util.is_vehicle_model(model)` | |
| `util.arm_ped(ped, kit)` | Gives a weapon kit ("Random Gun", "Assault", "Pistols", "Shotguns"...; `peds.weapon_kits()` lists them), or one weapon by its hash (API 5), and waits until it's done |
| `util.ground_z(pos)` | The ground's height there, or `nil` |
| `util.waypoint()` | The map waypoint as a `v3`, or `nil` |
| `util.current_time_millis()`, `util.seconds()` | |
| `util.script_name()` | |
| `util.is_key_down(key)`, `util.is_key_just_pressed(key)` | A key held now, or pressed this frame. `key` is a virtual-key code, a letter or digit (`"K"`), `"F1"`-`"F24"`, `"NUM0"`-`"NUM9"`, or a name: `SHIFT`, `CTRL`, `ALT`, `SPACE`, `ENTER`, `ESC`, `TAB`, `BACKSPACE`, `UP`, `DOWN`, `LEFT`, `RIGHT`, `INSERT`, `DELETE`, `HOME`, `END`, `PAGEUP`, `PAGEDOWN`, `LBUTTON`, `RBUTTON`, `MBUTTON` |
| `util.register_hotkey(key, fn)`, `util.remove_hotkey(id)` | `fn` runs (as a new thread) when the key is pressed: `"F5"`, `"Ctrl+F5"`, `"Shift+Alt+K"` or a key code, with exactly those modifiers held. Not while a text box is open. Mouse buttons can't be hotkeys |
| `util.get_frame_time()` | This script's Lua time per frame in ms (smoothed), and the recent worst |
| `util.share(key, value)`, `util.shared(key)` | A copy of `value` every script can read. `nil` removes it, and it goes when the script that shared it stops |
| `util.expose(name, fn)`, `util.call(script, name, ...)` | Lets other scripts run `fn`: `util.call("my_lib", "add", 2, 3)`. See [Sharing between scripts](#sharing-between-scripts) |
| `util.is_script_running(script)` | By file name, without `.lua` |
| `util.api_version`, `util.version` | The API's version and `"splitpath-kerosene <version>"`. `2` added directx, filesystem, keys, entity helpers, `native_info` and the sandbox; `3` added saved values, hotkeys, colour rows, frame time and sharing between scripts. `4` added events, built-in controls, textures, debug helpers and a console. `5` adds `peds` and `world` |

### Events

`util.on_event(name, fn)` returns an integer id. Each script can register up to 64 handlers.
`util.remove_event(id)` returns true if it removed a handler. Stopping the script clears them all.
Each notification queues a new coroutine, so handlers can yield. Removing a handler leaves already queued
calls alone. The first sample establishes a baseline. All scripts share one poll per watched state per frame.

```lua
local id = util.on_event("wanted_level_changed", function(new, old)
    util.log("Wanted level", old, "->", new)
end)
-- Later, util.remove_event(id) stops listening.
```

| Name | Arguments and timing |
|---|---|
| `vehicle_entered`, `vehicle_exited` | The player's vehicle handle. A direct switch reports the old vehicle first. Check `entities.exists` before using it. |
| `player_died`, `player_respawned` | No arguments. Waits for a valid player ped before reporting a return to life. |
| `wanted_level_changed` | New level, previous level |
| `waypoint_set`, `waypoint_removed` | Set receives a `v3` when a pin appears or moves in X/Y. Z can still be loading. Removal takes no arguments. |
| `script_started`, `script_stopped` | Another script's file name without `.lua`. Start means the chunk compiled and was scheduled. Registration does not replay earlier starts. |

The bundled `util.native_info` confidence labels are `corroborated` for `PED.GET_VEHICLE_PED_IS_USING`,
`ENTITY.IS_ENTITY_DEAD`, `PLAYER.GET_PLAYER_INDEX` and `HUD.IS_WAYPOINT_ACTIVE`. The position native
`MAP._GET_WAYPOINT_COORDS` is `guide`. These are unverified. `PLAYER.PLAYER_PED_ID` and
`PLAYER.GET_PLAYER_WANTED_LEVEL` are `verified-medium`. The engine uses the build-specific wanted call with
the player index because the SDK wrapper's signature differs.

### Sharing between scripts

Each script has its own Lua, so what passes between scripts is copied. That covers `nil`, booleans, numbers, strings,
entities, and tables of those; a `v3` stays a `v3`. Functions, tables that hold themselves, and tables nested more than
16 deep can't be copied, so trying raises an error.

```lua
-- my_lib.lua
util.expose("nearest_car", function(radius)
    local cars = entities.nearby_vehicles(radius or 50)
    return cars[1]
end)
util.share("my_lib.version", 1)

-- another script
if util.is_script_running("my_lib") then
    local car = util.call("my_lib", "nearest_car", 30)
end
```

An exposed function runs to the end at once: it can't `util.yield`, and it can't call back into the script calling
it. Its errors are raised in the caller as `my_lib.nearest_car: <message>`.

### players and entities

A model can be a name from `splitpath-kerosene\peds.txt` or `vehicles.txt` (`"sandking_4dr"`), `"0x..."`, or the 64-bit key.

| Function | |
|---|---|
| `players.user()`, `players.user_ped()` | Your player index, and the ped you control |
| `entities.create_ped([type,] model, pos, heading)` | Waits for the game; returns the ped or `nil` |
| `entities.create_vehicle(model, pos, heading)` | Waits for the game; returns the vehicle or `nil` |
| `entities.delete(e)` | |
| `entities.set_no_longer_needed(e)` | Hands it back to the game, which removes it once you're far away |
| `entities.exists(e)`, `entities.is_ped(e)` | |
| `entities.get_position(e)`, `entities.get_heading(e)`, `entities.get_offset(e, x, y, z)` | `get_offset` is relative to its facing (y is ahead) |
| `entities.teleport(e, pos)` | |
| `entities.get_model(e)` | The 64-bit key |
| `entities.get_user_vehicle_as_handle()` | The vehicle you're using, or `nil` |
| `entities.nearby_vehicles(radius, max)`, `entities.nearby_peds(radius, max)` | Around you, not counting yours or you. `get_all_vehicles_as_handles()` and `get_all_peds_as_handles()` are the same with 150 m |
| `entities.is_vehicle(e)` | |
| `entities.get_speed(e)`, `entities.get_velocity(e)`, `entities.set_velocity(e, v)` | m/s; the velocity is a world-space `v3` |
| `entities.set_heading(e, heading)` | Radians, like `get_heading` |
| `entities.get_health(e)`, `entities.set_health(e, health)` | |
| `entities.freeze(e, on)`, `entities.set_invincible(e, on)` | |
| `entities.apply_force(e, force [, type])` | An impulse through its centre of mass (type 1 unless given), the push Increased Mass uses |

These helpers use natives that splitpath-kerosene's own features call, so they are the safe way to do those things.

### peds and world

API 5: what the bundled scripts need beyond the natives. They run splitpath-kerosene's own code, with this game
build's ids, so a script doesn't have to know them.

| Function | |
|---|---|
| `peds.hire_bodyguard(ped)` | Into your squad (Spawner > Bodyguards), as Recruit Aimed Ped does, not armed. `true`, or `false` and why (squad full, police...) |
| `peds.bodyguards()` | Your guards still standing |
| `peds.ally(ped)` | On your side and as hard to scare as a guard, but not in the squad (a driver). Repeat it now and then |
| `peds.is_human(ped)` | `false` for animals |
| `peds.combat_style(ped, style)` | `{ability = 0..2, movement = 0..3, range = 0..3, target_loss = 0..2, on = {flags}, off = {flags}}`: ability Poor, Average, Professional; movement Stationary, Defensive, Will Advance, Will Retreat; range Near to Very Far; target loss Exit, Never Lose, Search. Flags by name: `"AlwaysFight"`, `"CanChaseTargetOnFoot"`, `"DisableFleeFromCombat"`, `"UseVehicle"`, `"DoDrivebys"`... (src/engine.h's `combat::Flag`) |
| `peds.fight(ped, target)`, `peds.in_combat_with(ped, target)` | |
| `peds.ignore_events(ped)`, `peds.clear_tasks(ped [, now])` | |
| `peds.put_in_vehicle(ped, vehicle [, seat])`, `peds.vehicle_of(ped)` | Seat -1 is the driver's |
| `peds.drive_to(ped, vehicle, pos, speed, style)`, `peds.drive_wander(ped, vehicle, speed, style)`, `peds.drive_after(ped, vehicle, target, speed, style)` | Speed in m/s, style the game's driving flags (786603 normal). `false` when this build has no such task |
| `peds.play_random_animation(ped)` | A people animation from the Animations page; returns its name |
| `peds.weapon_kits()`, `peds.weapon_categories()`, `peds.weapons_in(category)` | Kit names for `util.arm_ped`; `weapons_in` gives `{name, hash}` |
| `world.clear_area(radius [, what])` | World > Clear Area's sweep: 0 everything, 1 peds, 2 vehicles. Keeps you, your cars, bodyguards and story characters. Returns how many went |

### v3

`v3(x, y, z)`, `v3.new(x, y, z)` or `v3(other)` makes a table `{x, y, z}`. It supports `+`, `-`, `*` (by a number or by
another vector) and `/`, and `tostring`. The methods `get`, `set`, `copy`, `add`, `sub`, `mul` and `div` change the
vector in place. The rest are `magnitude`, `distance`, `distance2d`, `dot` and `normalise`.

### memory

These are buffers for natives that write their answer through a pointer. `memory.alloc(size)` returns an address, and
`memory.free(addr)` frees it. When the script stops, its blocks are freed. `memory.alloc_int()` is an 8-byte block. The read functions are `read_byte`,
`read_int`, `read_long`, `read_float`, `read_entity`, `read_vector3` and `read_string` (up to its NUL), each taking
`(addr [, offset])`. The write functions are `write_byte`, `write_int`, `write_long`, `write_float`, `write_vector3` and
`write_string` (adds a NUL), each taking `(addr, offset, value)`. A bad address raises an error.

### directx

Drawing on screen, in screen fractions: `0, 0` is the top left and `1, 1` the bottom right. Something drawn shows for
one frame, so draw it every frame you want it shown (in a tick handler or a `toggle_loop`). Nothing is drawn in clean
recording mode.

| Function | |
|---|---|
| `directx.draw_text(x, y, text [, align [, scale [, colour]]])` | `align` `0` left, `1` centre, `2` right; `scale` `1` is the menu's text size |
| `directx.draw_rect(x, y, w, h [, colour])` | |
| `directx.world_to_screen(pos)` | `x, y` of a world position, or `nil` when it's behind the camera |
| `directx.create_texture(path)` | Returns an image id for this script. Use PNG, JPEG, BMP, GIF or TIFF. Relative paths start in `scripts\`. Missing files, rejected paths and load failures raise errors. |
| `directx.draw_texture(id, x, y, w, h [, opacity])` | Draw from the top left in screen fractions every frame. Width must be positive. Height ? 0 preserves aspect ratio. Opacity defaults to 1 and clamps to 0?1. Hidden UI suppresses drawing. |
| `directx.aspect_ratio()` | Width / height, for drawing squares |

A colour is `{r = 1, g = 0.5, b = 0, a = 1}` (0 to 1, or `{1, 0.5, 0, 1}`), or an integer `0xRRGGBBAA`. Text is white
and a rectangle translucent black unless you give one.

```lua
util.create_tick_handler(function()
    local car = entities.get_user_vehicle_as_handle()
    if car then
        directx.draw_rect(0.40, 0.90, 0.20, 0.04, {0, 0, 0, 0.6})
        directx.draw_text(0.50, 0.92, string.format("%.0f km/h", entities.get_speed(car) * 3.6), 1, 1.4)
    end
end)
```

Load each image once. ViceHook has no release call, so the cache keeps up to 128 full paths across
scripts and restarts of individual scripts. Each script can open up to 32 distinct textures per run.
The sandbox rejects links and junctions below the data directory. ViceHook offers no rotation or tint here.

```lua
local icon = directx.create_texture("resources/icon.png")
util.create_tick_handler(function() directx.draw_texture(icon, 0.05, 0.05, 0.08, 0, 0.9) end)
```

### filesystem

Files inside the `splitpath-kerosene` folder. A relative path is inside `scripts\`.

| Function | |
|---|---|
| `filesystem.scripts_dir()`, `filesystem.store_dir()`, `filesystem.resources_dir()` | `scripts\`, `scripts\store\` (a script's saved data) and `scripts\resources\` (images, data files), with the trailing backslash |
| `filesystem.exists(path)`, `filesystem.is_dir(path)` | |
| `filesystem.mkdirs(path)` (or `mkdir`) | The folder and any missing parents |
| `filesystem.list_files(dir)` | Full paths of what's in it, sorted |
| `filesystem.read(path)`, `filesystem.write(path, text)` | A whole file at once; `nil` / `false` and the reason if it fails |

### Debugging

Open **Lua Scripts > Manage Scripts**, then **Console** under a running script. Type up to 256 characters using the US keyboard layout. Enter an expression such as
`util.script_name()` or a statement such as `counter = 0`. Each line runs in a new coroutine with that
script's globals, sandbox and two-second yield guard. It cannot see another coroutine's locals. Results
appear in a notification and in `ViceHook.log`. The console shows up to eight values, with types for
objects. A syntax or runtime error reports the problem and leaves the script running.

The `debug` table provides three functions, including in unrestricted mode.

| Function | Result |
|---|---|
| `debug.traceback([message [, level]])` | Stack trace of the current coroutine, starting at level 1 by default |
| `debug.getinfo(level_or_function [, what])` | Metadata table or `nil` for a missing frame. Options are `S` source, `l` line, `n` name, `u` parameter and upvalue counts, `t` tail call. Default `Slnut`. |
| `debug.getlocal(level, index)` | Name and scalar value of a named Lua local. Level 1 is the caller, index starts at 1. Objects return a name and `nil`. Missing locals, C frames, temporaries and private prelude frames are hidden. |

### Standard libraries

`string`, `table`, `math`, `utf8`, `coroutine`, `io`, `os` and `require`. `require` looks in
`splitpath-kerosene\lua\` and `splitpath-kerosene\scripts\lib\`. Coroutines of your own work, but `util.yield` inside one yields to it, not
to splitpath-kerosene.

**The sandbox.** A script you download can't touch the rest of your PC:
- `io.open`, `io.lines`, `io.input`, `io.output`, `os.remove`, `os.rename`, `loadfile` and `dofile` only reach files inside
  the `splitpath-kerosene` folder (a relative path is inside `scripts\`); anything else is an error.
- `io.popen`, `os.execute`, `os.exit` and `os.tmpname` are gone, and so are native modules (`package.loadlib`, the C
  searchers of `require`).
- `load` and `loadfile` only take source text, never precompiled chunks.

`os.time`, `os.clock`, `os.date` and `os.getenv` still work. If you trust every script you run and need more, add
`lua_unrestricted=1` to `splitpath-kerosene\settings.ini` and reload: the sandbox is off for scripts started after that.

## Writing scripts in an editor

`splitpath-kerosene\lua\types\` has annotations for [LuaLS](https://luals.github.io/) (the Lua extension for VS Code and
other editors): `api.lua` for this API and `natives.lua` for every native, with argument types and how sure each name
is. They give autocomplete and type hints; the game never loads them. In VS Code, add the folder to
`Lua.workspace.library` in your settings:

```json
"Lua.workspace.library": ["C:\\path\\to\\mods\\splitpath-kerosene\\lua\\types"]
```

## For splitpath-kerosene developers

- `src/lua_api.cpp` holds the whole layer: script states, the coroutine scheduler, native binding and the API.
- Lua 5.4.7 is in `third_party/lua`, unchanged. `build.bat` compiles it as C++ (`/TP`), so a Lua error unwinds through
  splitpath-kerosene's code like an exception.
- `tools/gen_lua_natives.py` makes `data/lua/natives.lua` and `data/lua/types/natives.lua` from the NativeDB in
  `third_party/nativedb`, with aliases for names that changed since the SDK's `natives.h`.
- `data/lua/types/api.lua` is written by hand: keep it in step with the API, and raise `kApiVersion` in
  `lua_api.cpp` when the API grows.
