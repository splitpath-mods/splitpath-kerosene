# splitpath-kerosene Lua scripts

splitpath-kerosene runs your own `.lua` scripts, in story mode. A script adds its own page to the menu, calls the game's natives,
spawns peds and vehicles and runs code every frame. Edit a script, press **Reload Running Scripts**, and the change is in
the game: no Visual Studio, no rebuilding splitpath-kerosene.

The API has the same shape as Stand's Lua API (`menu`, `util`, `entities`, `players`, `memory`, `v3`), so scripts
written for it read alike and much of what you know carries over. It is splitpath-kerosene's own, though, and offline only:
there are no other players, and nothing here touches the network.

## Using scripts

- Put `.lua` files in `mods\splitpath-kerosene\scripts\`.
- Open **Lua Scripts** on the main menu. Each script has a switch: switch it on, and its own page shows up below it.
- Scripts that are running when the game closes start again the next time it runs (the list is in `scripts\running.txt`).
  The first time, splitpath-kerosene starts the scripts it ships with (`vehicle_theft`).
- **Reload Running Scripts** stops each running script and loads it again from its file.
- An error is written to `ViceHook.log` with a stack trace, shown in the corner, and shown as **Last Error** under the
  script. An error in a menu callback or a thread stops only that callback. An error in the script's main body stops the
  script.
- A script that runs 2 seconds without `util.yield()` is stopped, so a loop that forgets to yield can't freeze the game.
- **Turn Everything Off** (Menu Settings) stops every script.

splitpath-kerosene ships with `vehicle_theft.lua`, **Vehicle Theft**: NPC car thieves. Read it for a full working example.

How its break-in works, for scripts of your own:
- `TASK_ENTER_VEHICLE(ped, vehicle, timeout, seat, speed, flags)`: `timeout` must be `-1` or above 0, because `0`
  ends the task at once. `seat` `-1` is the driver and `-2` is any seat. Flag `8` jacks whoever is in it, `1`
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

`util.require_natives()` loads `splitpath-kerosene\lua\natives.lua`: all 6,829 natives from the SDK's `natives.h`, by namespace
(`TASK.TASK_ENTER_VEHICLE(ped, car, -1, -1, 2.0, 9)`). How values cross over:

| In `natives.h` | In Lua |
|---|---|
| `Entity` (ped, vehicle, object) | an entity value, or `nil` for none. The same entity is always the same value, so `==` works and it can be a table key |
| `Vector3` | a `v3` (any table with `x`, `y`, `z` works as an argument) |
| `BOOL` | `true` / `false` (a number works as an argument) |
| `int`, `Hash` | an integer. A `Hash` argument can be a string, which is hashed with `util.joaat` |
| `float` | a number |
| `Any` | an integer (a raw cell). A string is passed as a pointer to its text, and a `memory.alloc` block as its address |

Most names come from code layout and have not been checked in game. The comment above each native in `natives.h` says
how sure its name is. A native that isn't in the running game raises an error instead of being called, and one that
crashes raises an error instead of taking the game down. Arguments that are missing count as `0`.

`util.native(id, args, ret)` binds a native that `natives.lua` doesn't have. `args` holds one letter per argument and
`ret` one letter for the result: `E` entity, `V` vector, `i` int, `u` Hash, `b` BOOL, `f` float, `a` Any, and `v` (no
result). For example, `local f = util.native(0x6C660BB25792A0F9, "Eb", "V")` binds the native with that id. After
SDK updates, run `python tools/gen_lua_natives.py` to remake `natives.lua`.

## API

### menu

Every function that adds a row takes `parent, name, command_names, help` first. `command_names` is accepted for
compatibility and ignored, because splitpath-kerosene has no command box. A row's function returns a reference to it.

| Function | |
|---|---|
| `menu.my_root()` | The script's page |
| `menu.list(parent, name, cmds, help)` | A sub-page; use its reference as a parent |
| `menu.action(parent, name, cmds, help, on_click)` | |
| `menu.toggle(parent, name, cmds, help, on_change(on), default_on)` | |
| `menu.toggle_loop(parent, name, cmds, help, on_tick, on_stop)` | `on_tick` runs every frame while it's on; returning `false` switches it off |
| `menu.slider(parent, name, cmds, help, min, max, default, step, on_change(value))` | Integers |
| `menu.slider_float(parent, name, cmds, help, min, max, default, step, on_change(value))` | In hundredths, like Stand: `0, 500, 150` is 0.00 to 5.00, starting at 1.50 |
| `menu.list_select(parent, name, cmds, help, options, default, on_change(value))` | `options`: names (the value is the position, from 1), or `{value, "name"}` pairs |
| `menu.text_input(parent, name, cmds, help, on_change(text), default)` | |
| `menu.divider(parent, name)` | A heading |
| `menu.readonly(parent, name, value)` | A line with a value on the right |
| `menu.get_value(ref)`, `menu.set_value(ref, value)` | `set_value` on a toggle runs its `on_change` |
| `menu.set_menu_name(ref, name)` | On `menu.my_root()`, it names the script's page |
| `menu.set_help_text(ref, help)`, `menu.set_visible(ref, bool)`, `menu.delete(ref)` | |
| `menu.is_open()` | |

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
| `util.arm_ped(ped, kit)` | Gives a weapon kit ("Random Gun", "Assault", "Pistols", "Shotguns"...) and waits until it's done |
| `util.ground_z(pos)` | The ground's height there, or `nil` |
| `util.waypoint()` | The map waypoint as a `v3`, or `nil` |
| `util.current_time_millis()`, `util.seconds()` | |
| `util.script_name()` | |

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

### v3

`v3(x, y, z)`, `v3.new(x, y, z)` or `v3(other)` makes a table `{x, y, z}`. It supports `+`, `-`, `*` (by a number or by
another vector) and `/`, and `tostring`. The methods `get`, `set`, `copy`, `add`, `sub`, `mul` and `div` change the
vector in place. The rest are `magnitude`, `distance`, `distance2d`, `dot` and `normalise`.

### memory

These are buffers for natives that write their answer through a pointer. `memory.alloc(size)` returns an address, and
`memory.free(addr)` frees it. When the script stops, its blocks are freed. The read functions are `read_byte`,
`read_int`, `read_long`, `read_float`, `read_entity` and `read_vector3`, each taking `(addr [, offset])`. The write
functions are `write_byte`, `write_int`, `write_long` and `write_float`, each taking `(addr, offset, value)`. A bad
address raises an error.

### Standard libraries

`string`, `table`, `math`, `utf8`, `coroutine`, `io`, `os` (without `os.exit`) and `require`. `require` looks in
`splitpath-kerosene\lua\` and `splitpath-kerosene\scripts\lib\`. Coroutines of your own work, but `util.yield` inside one yields to it, not
to splitpath-kerosene.

## For splitpath-kerosene developers

- `src/lua_api.cpp` holds the whole layer: script states, the coroutine scheduler, native binding and the API.
- Lua 5.4.7 is in `third_party/lua`, unchanged. `build.bat` compiles it as C++ (`/TP`), so a Lua error unwinds through
  splitpath-kerosene's code like an exception.
- `tools/gen_lua_natives.py` makes `data/lua/natives.lua` from `sdk/vicehook/inc/natives.h`.
