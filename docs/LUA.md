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
| `util.is_key_down(key)`, `util.is_key_just_pressed(key)` | A key held now, or pressed this frame. `key` is a virtual-key code, a letter or digit (`"K"`), `"F1"`-`"F24"`, `"NUM0"`-`"NUM9"`, or a name: `SHIFT`, `CTRL`, `ALT`, `SPACE`, `ENTER`, `ESC`, `TAB`, `BACKSPACE`, `UP`, `DOWN`, `LEFT`, `RIGHT`, `INSERT`, `DELETE`, `HOME`, `END`, `PAGEUP`, `PAGEDOWN`, `LBUTTON`, `RBUTTON`, `MBUTTON` |
| `util.api_version`, `util.version` | `2` for this API (directx, filesystem, keys, entity helpers, `native_info`, the sandbox), and `"splitpath-kerosene <version>"`. Check `util.api_version` to need a newer API |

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

### filesystem

Files inside the `splitpath-kerosene` folder. A relative path is inside `scripts\`.

| Function | |
|---|---|
| `filesystem.scripts_dir()`, `filesystem.store_dir()`, `filesystem.resources_dir()` | `scripts\`, `scripts\store\` (a script's saved data) and `scripts\resources\` (images, data files), with the trailing backslash |
| `filesystem.exists(path)`, `filesystem.is_dir(path)` | |
| `filesystem.mkdirs(path)` (or `mkdir`) | The folder and any missing parents |
| `filesystem.list_files(dir)` | Full paths of what's in it, sorted |
| `filesystem.read(path)`, `filesystem.write(path, text)` | A whole file at once; `nil` / `false` and the reason if it fails |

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
