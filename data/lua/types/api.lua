---@meta
-- splitpath-kerosene Lua API for editors (LuaLS / the Lua extension for VS Code): autocomplete and types only, never
-- loaded by the game. See docs/LUA.md. API version 4.

---An entity handle (ped, vehicle or object). The same entity is always the same value.
---@class Entity

---@class v3
---@field x number
---@field y number
---@field z number
---@overload fun(x?: number, y?: number, z?: number): v3
---@overload fun(other: v3): v3
v3 = {}
---@return v3
function v3.new(x, y, z) end
---@return number, number, number
function v3:get() end
---@return v3
function v3:set(x, y, z) end
---@return v3
function v3:copy() end
---@return v3
function v3:add(o) end
---@return v3
function v3:sub(o) end
---@return v3
function v3:mul(f) end
---@return v3
function v3:div(f) end
---@return number
function v3:magnitude() end
---@return number
function v3:distance(o) end
---@return number
function v3:distance2d(o) end
---@return number
function v3:dot(o) end
---@return v3
function v3:normalise() end

---A colour: {r, g, b, a} from 0 to 1 (named or by position), or an integer 0xRRGGBBAA.
---@alias Colour {r?: number, g?: number, b?: number, a?: number}|number[]|integer

---@class util
---@field api_version integer 2: directx, filesystem and keys; 3: saved values, hotkeys, colours, sharing between scripts. 4 adds events, built-ins, textures and debugging.
---@field version string "splitpath-kerosene <version>"
util = {}
---Give the frame back; carry on after `ms` milliseconds (0 or nil: next frame).
function util.yield(ms) end
function util.yield_once() end
---@param fn function
function util.create_thread(fn, ...) end
---@param fn fun(): boolean? return false to stop
function util.create_tick_handler(fn) end
---@param fn function runs when the script stops; can't yield
function util.on_stop(fn) end
---Queue a new coroutine on each change. Up to 64 handlers per script.
---@overload fun(name: 'vehicle_entered'|'vehicle_exited', fn: fun(vehicle: Entity)): integer
---@overload fun(name: 'wanted_level_changed', fn: fun(new: integer, old: integer)): integer
---@overload fun(name: 'waypoint_set', fn: fun(pos: v3)): integer
---@overload fun(name: 'script_started'|'script_stopped', fn: fun(name: string)): integer
---@param name 'player_died'|'player_respawned'|'waypoint_removed'
---@param fn fun()
---@return integer id
function util.on_event(name, fn) end
---@param id integer
---@return boolean removed
function util.remove_event(id) end
function util.stop_script() end
---Loads every native (data/lua/natives.lua) into the namespace tables.
function util.require_natives() end
---Binds a native by id. args: one letter per argument (E V i u b f a); ret: v E V i u b f a, or c1..c16 (cells).
---@return function
function util.native(id, args, ret) end
---@return {id: integer, name: string, args: string, ret: string, confidence: string, present: boolean}?
function util.native_info(native_fn) end
function util.toast(...) end
function util.log(...) end
---@return integer
function util.joaat(text) end
---@return integer
function util.model_key(name) end
---@param kind "peds"|"vehicles"
---@return {name: string, category: string, key: integer, state: integer}[]
function util.models(kind) end
---@return boolean
function util.is_ped_model(model) end
---@return boolean
function util.is_vehicle_model(model) end
---Gives a weapon kit ("Random Gun", "Assault", "Pistols", ...; peds.weapon_kits()) or one weapon by hash, and waits.
---@param kit string|integer
---@return boolean
function util.arm_ped(ped, kit) end
---@return number?
function util.ground_z(pos) end
---@return v3?
function util.waypoint() end
---@return integer
function util.current_time_millis() end
---@return number
function util.seconds() end
---@return string
function util.script_name() end
---A key held now: a virtual-key code, a letter or digit, "F1".."F24", "NUM0".."NUM9", or a name
---(SHIFT, CTRL, ALT, SPACE, ENTER, ESC, TAB, BACKSPACE, UP, DOWN, LEFT, RIGHT, INSERT, DELETE, HOME, END,
---PAGEUP, PAGEDOWN, LBUTTON, RBUTTON, MBUTTON).
---@param key integer|string
---@return boolean
function util.is_key_down(key) end
---The key went down this frame.
---@param key integer|string
---@return boolean
function util.is_key_just_pressed(key) end
---Runs fn (as a new thread) when the key is pressed: "F5", "Ctrl+F5", "Shift+Alt+K", or a key code. Not while a
---text box is open. Returns an id for util.remove_hotkey.
---@param key integer|string
---@param fn fun()
---@return integer
function util.register_hotkey(key, fn) end
---@param id integer
---@return boolean removed
function util.remove_hotkey(id) end
---A copy of value that every script can read with util.shared(key); nil removes it. It goes when this script
---stops. Values: nil, booleans, numbers, strings, entities and tables of those (no functions).
---@param key string
---@param value any
function util.share(key, value) end
---A copy of what a script shared under key, or nil.
---@param key string
---@return any
function util.shared(key) end
---Lets other scripts run fn with util.call(this script's name, name, ...); nil removes it.
---@param name string
---@param fn function?
function util.expose(name, fn) end
---Runs what another running script exposed, with copies of the arguments; returns copies of its results. It runs
---to the end at once (it can't util.yield); its errors are raised here.
---@param script string the file name without .lua
---@param name string
---@return any ...
function util.call(script, name, ...) end
---@param script string
---@return boolean
function util.is_script_running(script) end
---This script's Lua time per frame in ms (smoothed), and the recent worst.
---@return number avg_ms
---@return number peak_ms
function util.get_frame_time() end

---@class menu
menu = {}
---@return integer
function menu.my_root() end
---Add rows under Native Scripts. Each script owns its own rows.
---@param name "Vehicles"|"Peds"|"World"|"Player"|"Misc"
---@return integer
function menu.category(name) end
---@return integer
function menu.list(parent, name, cmds, help) end
---@return integer
function menu.action(parent, name, cmds, help, on_click) end
---@param on_change fun(on: boolean)
---@return integer
function menu.toggle(parent, name, cmds, help, on_change, default_on) end
---@param on_tick fun(): boolean? return false to switch it off
---@return integer
function menu.toggle_loop(parent, name, cmds, help, on_tick, on_stop) end
---@return integer
function menu.slider(parent, name, cmds, help, min, max, default, step, on_change) end
---Values in hundredths: 0, 500, 150 is 0.00 to 5.00, starting at 1.50.
---@return integer
function menu.slider_float(parent, name, cmds, help, min, max, default, step, on_change) end
---@return integer
function menu.list_select(parent, name, cmds, help, options, default, on_change) end
---@return integer
function menu.text_input(parent, name, cmds, help, on_change, default) end
---@return integer
function menu.divider(parent, name) end
---@return integer
function menu.readonly(parent, name, value) end
---A row that opens red, green, blue (and opacity, unless transparency is false) sliders and a hex box.
---@param default Colour
---@param transparency boolean?
---@param on_change fun(colour: {r: number, g: number, b: number, a: number})
---@return integer
function menu.colour(parent, name, cmds, help, default, transparency, on_change) end
menu.color = menu.colour
---Saves the row's value (scripts\state\<script>.ini) and puts it back the next time the script makes the row,
---running on_change if it differs. key: the name it's saved under (default "Page/Label").
---@param ref integer
---@param key string?
---@return integer ref
function menu.persist(ref, key) end
---The script's key for an action (runs it) or a toggle (flips it): "F6", "Ctrl+F7"...; nil removes it. You can
---change it in the script's Hotkeys page in Manage Scripts.
---@param ref integer
---@param key integer|string|nil
function menu.set_hotkey(ref, key) end
---The key in effect for the row ("Ctrl+F7"), or nil.
---@param ref integer
---@return string?
function menu.get_hotkey(ref) end
---Look up a supported built-in row by English path, e.g. "Vehicles>Increased Mass".
---@param path string
---@return integer? handle Negative for built-ins, nil if unavailable.
function menu.ref_by_path(path) end
---Run a built-in action or flip a built-in toggle.
---@param handle integer
function menu.trigger(handle) end
---Built-in floats use display units and lists start at 1.
---@param ref integer
---@return any
function menu.get_value(ref) end
---Built-in values must be within the row's range.
---@param ref integer
---@param value any
function menu.set_value(ref, value) end
function menu.set_menu_name(ref, name) end
function menu.set_help_text(ref, help) end
function menu.set_visible(ref, visible) end
function menu.delete(ref) end
---@return boolean
function menu.is_open() end

---@class players
players = {}
---@return integer
function players.user() end
---@return Entity
function players.user_ped() end

---@class entities
entities = {}
---@return Entity?
function entities.create_ped(model, pos, heading) end
---@return Entity?
function entities.create_vehicle(model, pos, heading) end
---@return boolean
function entities.delete(e) end
function entities.set_no_longer_needed(e) end
---@return boolean
function entities.exists(e) end
---@return boolean
function entities.is_ped(e) end
---@return boolean
function entities.is_vehicle(e) end
---@return v3?
function entities.get_position(e) end
---Radians, as the game uses them.
---@return number?
function entities.get_heading(e) end
---@param heading number radians
function entities.set_heading(e, heading) end
---Relative to its facing (y is ahead).
---@return v3?
function entities.get_offset(e, x, y, z) end
function entities.teleport(e, pos) end
---@return integer?
function entities.get_model(e) end
---@return Entity?
function entities.get_user_vehicle_as_handle() end
---@return Entity[]
function entities.nearby_vehicles(radius, max) end
---@return Entity[]
function entities.nearby_peds(radius, max) end
---@return Entity[]
function entities.get_all_vehicles_as_handles() end
---@return Entity[]
function entities.get_all_peds_as_handles() end
---Metres per second.
---@return number?
function entities.get_speed(e) end
---World-space velocity in m/s.
---@return v3?
function entities.get_velocity(e) end
function entities.set_velocity(e, velocity) end
---@return integer?
function entities.get_health(e) end
function entities.set_health(e, health) end
function entities.freeze(e, frozen) end
function entities.set_invincible(e, on) end
---An impulse through its centre of mass (force type 1 unless given).
function entities.apply_force(e, force, force_type) end

---@class memory
memory = {}
---@return integer
function memory.alloc(size) end
---@return integer
function memory.alloc_int() end
function memory.free(addr) end
---@return integer
function memory.read_byte(addr, offset) end
---@return integer
function memory.read_int(addr, offset) end
---@return integer
function memory.read_long(addr, offset) end
---@return number
function memory.read_float(addr, offset) end
---@return Entity?
function memory.read_entity(addr, offset) end
---@return v3
function memory.read_vector3(addr, offset) end
---@return string
function memory.read_string(addr, offset) end
function memory.write_byte(addr, offset, value) end
function memory.write_int(addr, offset, value) end
function memory.write_long(addr, offset, value) end
function memory.write_float(addr, offset, value) end
function memory.write_vector3(addr, offset, value) end
function memory.write_string(addr, offset, text) end

---Drawing on screen in screen fractions (0..1, top left is 0, 0). Draw every frame you want it shown.
---@class directx
directx = {}
---@param align? integer 0 left, 1 centre, 2 right
---@param scale? number 1 is the menu's text size
---@param colour? Colour
function directx.draw_text(x, y, text, align, scale, colour) end
---@param colour? Colour
function directx.draw_rect(x, y, w, h, colour) end
---@return number? x, number? y nil when it's behind the camera
function directx.world_to_screen(pos) end
---@return number
function directx.aspect_ratio() end
---Open a PNG, JPEG, BMP, GIF or TIFF. Cached by full path, up to 32 per script.
---@param path string
---@return integer id
function directx.create_texture(path) end
---Draw each frame from the top left in screen fractions. Hidden with the UI.
---@param id integer
---@param x number
---@param y number
---@param w number Positive width
---@param h number Zero or negative keeps aspect ratio
---@param opacity? number Defaults to 1, clamped to 0..1
function directx.draw_texture(id, x, y, w, h, opacity) end

---Files inside the splitpath-kerosene folder. A relative path is inside scripts\.
---@class filesystem
filesystem = {}
---@return string
function filesystem.scripts_dir() end
---scripts\store\: for a script's saved data.
---@return string
function filesystem.store_dir() end
---scripts\resources\: for a script's images and data files.
---@return string
function filesystem.resources_dir() end
---@return boolean
function filesystem.exists(path) end
---@return boolean
function filesystem.is_dir(path) end
---Makes the folder and any missing parents.
---@return boolean
function filesystem.mkdirs(path) end
---@return boolean
function filesystem.mkdir(path) end
---@return string[]
function filesystem.list_files(dir) end
---@return string?, string? err
function filesystem.read(path) end
---@return boolean, string? err
function filesystem.write(path, text) end

---Only these three debug functions are available in Kerosene.
debug = {}
---@param message? string
---@param level? integer Default 1, the caller
---@return string
function debug.traceback(message, level) end
---Metadata only. Options S, l, n, u and t.
---@param level_or_function integer|function
---@param what? string
---@return {source?: string, short_src?: string, what?: string, linedefined?: integer, lastlinedefined?: integer, currentline?: integer, name?: string, namewhat?: string, nups?: integer, nparams?: integer, isvararg?: boolean, istailcall?: boolean}?
function debug.getinfo(level_or_function, what) end
---Named Lua locals only. Objects are withheld.
---@param level integer
---@param index integer
---@return string? name
---@return string|number|boolean|nil value
function debug.getlocal(level, index) end

---@class peds API 5: splitpath-kerosene's own ped helpers (its squad, combat styles, driving, animations).
peds = {}
---@return boolean ok
---@return string? why
function peds.hire_bodyguard(ped) end
---@return Entity[]
function peds.bodyguards() end
function peds.ally(ped) end
---@return boolean
function peds.is_human(ped) end
---@param style {ability?: integer, movement?: integer, range?: integer, target_loss?: integer, on?: string[], off?: string[]}
function peds.combat_style(ped, style) end
function peds.fight(ped, target) end
---@return boolean
function peds.in_combat_with(ped, target) end
function peds.ignore_events(ped) end
---@param now? boolean
function peds.clear_tasks(ped, now) end
---@param seat? integer -1 the driver's
---@return boolean
function peds.put_in_vehicle(ped, vehicle, seat) end
---@return Entity?
function peds.vehicle_of(ped) end
---@param speed number m/s
---@param style? integer the game's driving flags (786603 normal)
---@return boolean
function peds.drive_to(ped, vehicle, pos, speed, style) end
---@return boolean
function peds.drive_wander(ped, vehicle, speed, style) end
---@return boolean
function peds.drive_after(ped, vehicle, target, speed, style) end
---@return string? name
function peds.play_random_animation(ped) end
---@return string[]
function peds.weapon_kits() end
---@return string[]
function peds.weapon_categories() end
---@return {name: string, hash: integer}[]
function peds.weapons_in(category) end

---@class world API 5
world = {}
---World > Clear Area's sweep. what: 0 everything, 1 peds, 2 vehicles. Returns how many went.
---@param what? integer
---@return integer
function world.clear_area(radius, what) end
