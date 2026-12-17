-- Area Effects: everything within a radius around you, vehicles and people. Repair, wreck, open, launch, levitate,
-- make them dance, stop traffic, start riots... Your car, your last car (if you want), you and your bodyguards are
-- always left alone.
util.require_natives()
math.randomseed(os.time())

local root = menu.list(menu.category("World"), "Area Effects", {},
    "Do things to every vehicle and person within a radius around you, up to 1.5 km.")

local function say(msg)
    util.toast(msg)
    util.log("area effects: " .. msg)
end

local warned = {}
local function call(tag, fn, ...)
    local ok, err = pcall(fn, ...)
    if not ok and not warned[tag] then
        warned[tag] = true
        util.log("area effects: " .. tag .. ": " .. tostring(err))
    end
    return ok
end

local function me() return players.user_ped() end
local function now() return util.current_time_millis() end

-- ============================================================ Settings
local radius, max_count, spare_last, spare_guards = 100, 120, true, true
local last_car = nil

util.create_tick_handler(function()
    local v = entities.get_user_vehicle_as_handle()
    if v then last_car = v end
    return true
end)

-- The vehicles and people in range, refreshed at most 4 times a second (the loops below run every frame).
local cache = {veh = {}, ped = {}, at = {veh = 0, ped = 0}}

local settings = menu.list(root, "Radius & Settings", {}, "How far it reaches and what it leaves alone.")
menu.slider(settings, "Radius", {}, "Metres around you. The game only keeps vehicles and people about 300 m to 1 km out, "
    .. "so a bigger radius reaches everything there is.", 10, 1500, 100, 10, function(v) radius = v end)
menu.slider(settings, "Most at Once", {}, "The most vehicles and the most people each effect touches.", 10, 300, 120, 10,
    function(v) max_count = v end)
menu.toggle(settings, "Spare My Last Car", {}, "Leave the last car you drove alone too.", function(on) spare_last = on end,
    true)
menu.toggle(settings, "Spare My Bodyguards", {}, "Leave your bodyguards alone. Off: they count as people in range "
    .. "too, so People > Delete All removes them.", function(on)
        spare_guards = on
        cache.at.ped = 0
    end, true)
local in_range_ref = menu.readonly(settings, "In Range", "-")


local function bodyguard_set()
    local set = {}
    local ok, list = pcall(peds.bodyguards)
    if ok and list then for _, g in ipairs(list) do set[g] = true end end
    return set
end

local function vehicles_in_range()
    if now() - cache.at.veh < 250 then return cache.veh end
    local mine = entities.get_user_vehicle_as_handle()
    local list = {}
    for _, v in ipairs(entities.nearby_vehicles(radius, max_count)) do
        if v ~= mine and not (spare_last and v == last_car) and entities.exists(v) then list[#list + 1] = v end
    end
    cache.veh, cache.at.veh = list, now()
    return list
end

local function peds_in_range()
    if now() - cache.at.ped < 250 then return cache.ped end
    local p0, mine = me(), entities.get_user_vehicle_as_handle()
    local guards = spare_guards and bodyguard_set() or {}
    local list = {}
    for _, p in ipairs(entities.nearby_peds(radius, max_count)) do
        if p ~= p0 and not guards[p] and entities.exists(p) and not (mine and peds.vehicle_of(p) == mine) then
            local ok, player = pcall(function() return PED.IS_PED_A_PLAYER(p) end)
            if not (ok and player) then list[#list + 1] = p end
        end
    end
    cache.ped, cache.at.ped = list, now()
    return list
end

local function each_vehicle(fn) for _, v in ipairs(vehicles_in_range()) do fn(v) end end
local function each_ped(fn) for _, p in ipairs(peds_in_range()) do fn(p) end end
local function count_v(fn) local n = 0 each_vehicle(function(v) fn(v) n = n + 1 end) return n end
local function count_p(fn) local n = 0 each_ped(function(p) fn(p) n = n + 1 end) return n end

local function forward_of(e)
    local p, f = entities.get_position(e), entities.get_offset(e, 0.0, 1.0, 0.0)
    if not p or not f then return v3(0.0, 1.0, 0.0) end
    return v3(f.x - p.x, f.y - p.y, f.z - p.z)
end

-- Unit vector from you to e, flat.
local function away_from_me(e)
    local c, p = entities.get_position(me()), entities.get_position(e)
    if not c or not p then return v3(0.0, 0.0, 0.0), 0 end
    local dx, dy = p.x - c.x, p.y - c.y
    local len = math.sqrt(dx * dx + dy * dy)
    if len < 0.5 then return v3(0.0, 0.0, 0.0), len end
    return v3(dx / len, dy / len, 0.0), len
end

local function driver_of(v)
    local ok, d = pcall(function() return VEHICLE.GET_PED_IN_VEHICLE_SEAT(v, -1) end)
    if ok and d and d ~= 0 and entities.exists(d) then return d end
    return nil
end

local WHEELS = {0, 1, 2, 3, 4, 5, 45, 47}

-- Makes a ped a fighter that won't wander off or run: it ignores what happens around it, always fights, never flees,
-- and draws a gun (the same set-up as Simple Trainer's attackers).
local fighters = {}
local function make_fighter(p)
    if fighters[p] then return end
    fighters[p] = true
    peds.clear_tasks(p, true)
    call("keep", function() PED.SET_PED_KEEP_TASK(p, true) end)
    peds.ignore_events(p)
    peds.combat_style(p, {
        ability = 2, movement = 2, range = 1, target_loss = 1,
        on = {"AlwaysFight", "CanChaseTargetOnFoot", "CanFightArmedPedsWhenNotArmed", "DisableFleeFromCombat"},
        off = {"AlwaysFlee", "CanBeOverwhelmed"},
    })
    util.arm_ped(p, "Random Gun")
end

-- Stops what a ped is doing and makes it listen only to the next task (for hands up, cower, follow...).
local function take_over(p)
    peds.clear_tasks(p, true)
    peds.ignore_events(p)
    call("keep", function() PED.SET_PED_KEEP_TASK(p, true) end)
end

local function repair(v)
    call("fixed", function() VEHICLE.SET_VEHICLE_FIXED(v) end)
    call("engine_hp", function() VEHICLE.SET_VEHICLE_ENGINE_HEALTH(v, 1000.0) end)
    call("body_hp", function() VEHICLE.SET_VEHICLE_BODY_HEALTH(v, 1000.0) end)
    call("tank_hp", function() VEHICLE.SET_VEHICLE_PETROL_TANK_HEALTH(v, 1000.0) end)
    for _, w in ipairs(WHEELS) do call("tyre_fix", function() VEHICLE.SET_VEHICLE_TYRE_FIXED(v, w) end) end
    call("dirt", function() VEHICLE.SET_VEHICLE_DIRT_LEVEL(v, 0.0) end)
end

-- ============================================================ Vehicles
local vroot = menu.list(root, "Vehicles", {}, "Every vehicle in range.")

-- ---- Condition
local cond = menu.list(vroot, "Repair & Damage", {}, "Fix them, wreck them, blow them up.")
menu.action(cond, "Repair All", {}, "Engine, body, fuel tank and tyres, and cleaned.", function()
    say(count_v(repair) .. " vehicle(s) repaired")
end)
menu.toggle_loop(cond, "Keep Repaired", {}, "Repairs them again every second.", function()
    each_vehicle(repair)
    util.yield(1000)
end)
menu.toggle_loop(cond, "Indestructible", {}, "Nothing in range can be damaged.", function()
    each_vehicle(function(v) call("god", function() ENTITY.SET_ENTITY_CAN_BE_DAMAGED(v, false) end) end)
end, function()
    each_vehicle(function(v) call("god_off", function() ENTITY.SET_ENTITY_CAN_BE_DAMAGED(v, true) end) end)
end)
menu.action(cond, "Kill Engines", {}, "Engines smoke and won't run until repaired.", function()
    say(count_v(function(v) call("kill_engine", function() VEHICLE.SET_VEHICLE_ENGINE_HEALTH(v, -4000.0) end) end)
        .. " engine(s) killed")
end)
menu.toggle_loop(cond, "Wreck Continuously", {}, "Beats every car in range into scrap, again and again.", function()
    each_vehicle(function(v)
        call("wreck_body", function() VEHICLE.SET_VEHICLE_BODY_HEALTH(v, 0.0) end)
        call("wreck_engine", function() VEHICLE.SET_VEHICLE_ENGINE_HEALTH(v, 0.0) end)
    end)
end)
menu.action(cond, "Burst All Tyres", {}, "", function()
    say(count_v(function(v)
        call("can_burst", function() VEHICLE.SET_VEHICLE_TYRES_CAN_BURST(v, true) end)
        for _, w in ipairs(WHEELS) do call("burst", function() VEHICLE.SET_VEHICLE_TYRE_BURST(v, w, true, 1000.0) end) end
    end) .. " vehicle(s) on their rims")
end)
menu.action(cond, "Explode All", {}, "Blows up every vehicle in range.", function()
    say(count_v(function(v) call("explode", function() VEHICLE.EXPLODE_VEHICLE(v, true, false, 0) end) end)
        .. " vehicle(s) blown up")
end)
menu.toggle_loop(cond, "Explode As They Come", {}, "Any vehicle that comes into range blows up.", function()
    each_vehicle(function(v) call("explode", function() VEHICLE.EXPLODE_VEHICLE(v, true, false, 0) end) end)
    util.yield(500)
end)
menu.action(cond, "Delete All", {}, "Removes every vehicle in range.", function()
    say(count_v(function(v) entities.delete(v) end) .. " vehicle(s) deleted")
end)

-- ---- Doors, windows, locks, lights
local body = menu.list(vroot, "Doors, Locks & Lights", {}, "Doors, windows, locks, alarms, horns and lights.")
menu.action(body, "Open All Doors", {}, "", function()
    say(count_v(function(v)
        for i = 0, 5 do call("door_open", function() VEHICLE.SET_VEHICLE_DOOR_OPEN(v, i, false, false) end) end
    end) .. " vehicle(s) opened")
end)
menu.action(body, "Close All Doors", {}, "", function()
    count_v(function(v) call("doors_shut", function() VEHICLE.SET_VEHICLE_DOORS_SHUT(v, false) end) end)
end)
menu.action(body, "Break Off All Doors", {}, "Doors, hoods and trunks fall onto the road.", function()
    say(count_v(function(v)
        for i = 0, 5 do call("door_break", function() VEHICLE.SET_VEHICLE_DOOR_BROKEN(v, i, false) end) end
    end) .. " vehicle(s) stripped")
end)
menu.action(body, "Smash All Windows", {}, "", function()
    count_v(function(v) for i = 0, 7 do call("smash", function() VEHICLE.REMOVE_VEHICLE_WINDOW(v, i) end) end end)
end)
menu.action(body, "Lock All", {}, "Nobody can get in.", function()
    say(count_v(function(v) call("lock", function() VEHICLE.SET_VEHICLE_DOORS_LOCKED(v, 10) end) end) .. " locked")
end)
menu.action(body, "Unlock All", {}, "Anyone can get in.", function()
    say(count_v(function(v)
        call("unlock", function() VEHICLE.SET_VEHICLE_DOORS_LOCKED(v, 1) end)
        call("unlock_players", function() VEHICLE.SET_VEHICLE_DOORS_LOCKED_FOR_ALL_PLAYERS(v, false) end)
    end) .. " unlocked")
end)
-- The game has no "sound the alarm now" call here: an armed alarm goes off on a break-in, so this arms it, locks it
-- the break-in way and breaks a rear window (the front ones stay whole), then counts the alarms that went off.
menu.action(body, "Set Off Alarms", {}, "Arms every alarm and breaks a rear window, which sets it off.", function()
    local list = vehicles_in_range()
    for _, v in ipairs(list) do
        call("alarm", function() VEHICLE.SET_VEHICLE_ALARM(v, true) end)
        call("alarm_lock", function() VEHICLE.SET_VEHICLE_DOORS_LOCKED(v, 7) end)
    end
    util.yield(100)
    for _, v in ipairs(list) do call("alarm_smash", function() VEHICLE.REMOVE_VEHICLE_WINDOW(v, 1) end) end
    util.yield(400)
    local going = 0
    for _, v in ipairs(list) do
        local ok, on = pcall(function() return VEHICLE.IS_VEHICLE_ALARM_ACTIVATED(v) end)
        if ok and on then going = going + 1 end
    end
    say(going .. " of " .. #list .. " alarm(s) going off")
end)
menu.toggle_loop(body, "Hazard Lights", {}, "Every car flashes both indicators.", function()
    each_vehicle(function(v)
        call("hazard_l", function() VEHICLE.SET_VEHICLE_INDICATOR_LIGHTS(v, 0, true) end)
        call("hazard_r", function() VEHICLE.SET_VEHICLE_INDICATOR_LIGHTS(v, 1, true) end)
    end)
    util.yield(500)
end, function()
    each_vehicle(function(v)
        call("hazard_l", function() VEHICLE.SET_VEHICLE_INDICATOR_LIGHTS(v, 0, false) end)
        call("hazard_r", function() VEHICLE.SET_VEHICLE_INDICATOR_LIGHTS(v, 1, false) end)
    end)
end)
menu.list_select(body, "Headlights", {}, "Normal: the game decides.", {"Normal", "Always Off", "Always On"}, 1, function(i)
    count_v(function(v) call("lights", function() VEHICLE.SET_VEHICLE_LIGHTS(v, i - 1) end) end)
end)

-- ---- Engines and drivers
local eng = menu.list(vroot, "Engines & Drivers", {}, "Switch engines off, throw drivers out, make them drive mad.")
menu.toggle_loop(eng, "Engines Off", {}, "Every engine in range stays off.", function()
    each_vehicle(function(v) call("engine_off", function() VEHICLE.SET_VEHICLE_ENGINE_ON(v, false, true, true) end) end)
end, function()
    each_vehicle(function(v) call("engine_on", function() VEHICLE.SET_VEHICLE_ENGINE_ON(v, true, true, false) end) end)
end)
menu.action(eng, "Start All Engines", {}, "Starts every engine, even of empty cars.", function()
    count_v(function(v) call("engine_on", function() VEHICLE.SET_VEHICLE_ENGINE_ON(v, true, true, false) end) end)
end)
menu.action(eng, "Throw Drivers Out", {}, "Everyone gets out of their vehicle.", function()
    local n = 0
    each_vehicle(function(v)
        local d = driver_of(v)
        if d and call("leave", function() TASK.TASK_LEAVE_ANY_VEHICLE(d, 0, 4160) end) then n = n + 1 end
    end)
    say(n .. " driver(s) out")
end)
menu.action(eng, "Drivers Go Crazy", {}, "Every driver floors it and drives recklessly.", function()
    local n = 0
    each_vehicle(function(v)
        local d = driver_of(v)
        if d then
            call("crazy_ability", function() PED.SET_DRIVER_ABILITY(d, 1.0) end)
            call("crazy_aggr", function() PED.SET_DRIVER_AGGRESSIVENESS(d, 1.0) end)
            call("crazy_keep", function() PED.SET_PED_KEEP_TASK(d, true) end)
            if peds.drive_wander(d, v, 60.0, 787260) then n = n + 1 end
        end
    end)
    say(n .. " driver(s) gone crazy")
end)
menu.action(eng, "Drivers Calm Down", {}, "Back to normal driving.", function()
    each_vehicle(function(v)
        local d = driver_of(v)
        if d then
            call("calm_aggr", function() PED.SET_DRIVER_AGGRESSIVENESS(d, 0.0) end)
            peds.drive_wander(d, v, 15.0, 786603)
        end
    end)
end)

-- ---- Movement
local move = menu.list(vroot, "Movement", {}, "Launch, fling, stop, spin, flip, pull, push, levitate and dance.")
local launch_speed, sling_speed, push_speed, chaos_speed = 25, 40, 25, 100

menu.slider(move, "Launch Speed", {}, "Metres per second up for Launch.", 5, 100, 25, 5, function(v) launch_speed = v end)
menu.action(move, "Launch", {}, "Throws every vehicle straight up.", function()
    count_v(function(v)
        local vel = entities.get_velocity(v) or v3(0.0, 0.0, 0.0)
        entities.set_velocity(v, v3(vel.x, vel.y, launch_speed + 0.0))
    end)
end)
menu.slider(move, "Slingshot Speed", {}, "Metres per second for Slingshot.", 10, 120, 40, 5, function(v) sling_speed = v end)
menu.action(move, "Slingshot", {}, "Flings every vehicle forwards and up the way it faces.", function()
    count_v(function(v)
        local f = forward_of(v)
        entities.set_velocity(v, v3(f.x * sling_speed, f.y * sling_speed, sling_speed * 0.6))
    end)
end)
menu.action(move, "Boost Forward", {}, "Every vehicle shoots ahead at the slingshot speed.", function()
    count_v(function(v) call("boost", function() VEHICLE.SET_VEHICLE_FORWARD_SPEED(v, sling_speed + 0.0, false) end) end)
end)
menu.slider(move, "Push Speed", {}, "Metres per second for Push Away and Pull to Me.", 5, 80, 25, 5, function(v) push_speed = v end)
menu.action(move, "Push Away", {}, "Blows every vehicle away from you.", function()
    count_v(function(v)
        local d = away_from_me(v)
        entities.set_velocity(v, v3(d.x * push_speed, d.y * push_speed, push_speed * 0.3))
    end)
end)
menu.action(move, "Pull to Me", {}, "Every vehicle flies towards you. Keep clear.", function()
    count_v(function(v)
        local d, len = away_from_me(v)
        local s = math.min(push_speed, len)
        entities.set_velocity(v, v3(-d.x * s, -d.y * s, 4.0))
    end)
end)
menu.action(move, "Brake", {}, "Every vehicle stops dead.", function()
    count_v(function(v) entities.set_velocity(v, v3(0.0, 0.0, 0.0)) end)
end)
menu.toggle_loop(move, "Halt Traffic", {}, "Nothing in range moves while this is on.", function()
    each_vehicle(function(v)
        call("handbrake", function() VEHICLE.SET_VEHICLE_HANDBRAKE(v, true) end)
        local vel = entities.get_velocity(v)
        if vel and (math.abs(vel.x) + math.abs(vel.y)) > 0.5 then entities.set_velocity(v, v3(0.0, 0.0, vel.z)) end
    end)
end, function()
    each_vehicle(function(v) call("handbrake_off", function() VEHICLE.SET_VEHICLE_HANDBRAKE(v, false) end) end)
end)
menu.action(move, "Flip Upside Down", {}, "", function()
    count_v(function(v)
        local h = entities.get_heading(v) or 0.0
        call("flip", function() ENTITY.SET_ENTITY_ROTATION(v, v3(180.0, 0.0, math.deg(h)), 2, true) end)
    end)
end)
menu.action(move, "Spin", {}, "Every vehicle spins like a top.", function()
    count_v(function(v)
        call("spin", function() ENTITY.SET_ENTITY_ANGULAR_VELOCITY(v, v3(0.0, 0.0, 12.0)) end)
        local vel = entities.get_velocity(v) or v3(0.0, 0.0, 0.0)
        entities.set_velocity(v, v3(vel.x, vel.y, 3.0))
    end)
end)

-- Levitate: each car hovers a few metres above where it was when it started, so none drift out of range. Every car
-- it touched gets its gravity back when it goes off, wherever it is by then (out of range too), and is nudged down
-- so the physics wakes up and it falls.
local levitating = {}
local hover_height = 8
menu.slider(move, "Levitate Height", {}, "Metres above the ground they float at.", 2, 40, 8, 1, function(v) hover_height = v end)

local function release_all()
    local n = 0
    for v in pairs(levitating) do
        if entities.exists(v) then
            call("gravity_on", function() VEHICLE.SET_VEHICLE_GRAVITY(v, true) end)
            call("has_gravity", function() ENTITY.SET_ENTITY_HAS_GRAVITY(v, true) end)
            local vel = entities.get_velocity(v) or v3(0.0, 0.0, 0.0)
            entities.set_velocity(v, v3(vel.x, vel.y, -2.0))
            n = n + 1
        end
    end
    levitating = {}
    return n
end

menu.toggle_loop(move, "Levitate", {}, "Every vehicle in range floats up and hovers. Off: they all drop.", function()
    each_vehicle(function(v)
        local st = levitating[v]
        if not st then
            local p = entities.get_position(v)
            if not p then return end
            st = {z = (util.ground_z(p) or p.z) + hover_height}
            levitating[v] = st
            call("gravity_off", function() VEHICLE.SET_VEHICLE_GRAVITY(v, false) end)
        end
        local p = entities.get_position(v)
        if p then
            local dz = st.z - p.z
            local vel = entities.get_velocity(v) or v3(0.0, 0.0, 0.0)
            entities.set_velocity(v, v3(vel.x * 0.95, vel.y * 0.95, math.max(-4.0, math.min(4.0, dz))))
        end
    end)
end, function()
    say(release_all() .. " vehicle(s) dropped")
end)

-- Dancing: every car bounces on its suspension and rocks from side to side to a beat.
local dance_bpm = 120
menu.slider(move, "Dance Tempo", {}, "Beats per minute for Dancing Vehicles.", 60, 200, 120, 10, function(v) dance_bpm = v end)
local last_beat = -1
menu.toggle_loop(move, "Dancing Vehicles", {}, "Every car in range hops and rocks to the tempo.", function()
    local beat_ms = 60000 / dance_bpm
    local beat = math.floor(now() / beat_ms)
    if beat == last_beat then return end
    last_beat = beat
    local side = (beat % 2 == 0) and 1.0 or -1.0
    each_vehicle(function(v)
        local vel = entities.get_velocity(v) or v3(0.0, 0.0, 0.0)
        if math.abs(vel.z) < 2.0 then entities.set_velocity(v, v3(vel.x, vel.y, 3.2)) end
        local f = forward_of(v)
        -- roll about the car's own forward axis: left on one beat, right on the next
        call("rock", function() ENTITY.SET_ENTITY_ANGULAR_VELOCITY(v, v3(f.x * 3.0 * side, f.y * 3.0 * side, 0.0)) end)
    end)
end)

menu.slider(move, "Chaos Speed", {}, "The speed vehicles are forced to while Chaos is on.", 30, 300, 100, 10,
    function(v) chaos_speed = v end)
menu.toggle_loop(move, "Vehicle Chaos", {}, "Every car drives itself flat out, out of control.", function()
    each_vehicle(function(v)
        call("chaos_control", function() VEHICLE.SET_VEHICLE_OUT_OF_CONTROL(v, false, true, 0) end)
        call("chaos_speed", function() VEHICLE.SET_VEHICLE_FORWARD_SPEED(v, chaos_speed + 0.0, false) end)
    end)
end, function()
    each_vehicle(function(v) call("chaos_off", function() VEHICLE.SET_VEHICLE_OUT_OF_CONTROL(v, false, false, 0) end) end)
end)

-- ============================================================ Gravity
-- The game's own gravity level does nothing in GTA VI, so this takes gravity away from each vehicle in range and gives
-- back the chosen share of it as a push down every frame (9.81 m/s2 x share). Back to Normal gives every vehicle it
-- touched its gravity again, wherever it is.
local GRAVITY_NAMES = {"Normal", "Half", "Moon (1/6)", "Floaty (1/20)", "None"}
local GRAVITY_SHARE = {1.0, 0.5, 1 / 6, 0.05, 0.0}
local gravity_share, gravity_mine = 1.0, false
local light = {}   -- vehicles whose gravity this took
local last_frame = now()

local function restore_gravity()
    for v in pairs(light) do
        if entities.exists(v) then call("gravity_back", function() ENTITY.SET_ENTITY_HAS_GRAVITY(v, true) end) end
    end
    light = {}
end

local gpage = menu.list(root, "Gravity", {}, "Low gravity for every vehicle in range (the game's world gravity setting "
    .. "does nothing in this game).")
menu.list_select(gpage, "Gravity", {}, "How much of normal gravity vehicles in range keep.", GRAVITY_NAMES, 1, function(i)
    gravity_share = GRAVITY_SHARE[i] or 1.0
    if gravity_share >= 1.0 then restore_gravity() end
    util.log("area effects: gravity " .. (GRAVITY_NAMES[i] or "?"))
end)
menu.toggle(gpage, "My Car Too", {}, "Your own car floats as well.", function(on)
    gravity_mine = on
    if not on then
        local v = entities.get_user_vehicle_as_handle()
        if v and light[v] then
            call("gravity_back", function() ENTITY.SET_ENTITY_HAS_GRAVITY(v, true) end)
            light[v] = nil
        end
    end
end, false)

util.create_tick_handler(function()
    local t = now()
    local dt = math.max(0.0, math.min(0.1, (t - last_frame) / 1000.0))
    last_frame = t
    if gravity_share >= 1.0 then return true end
    local list = vehicles_in_range()
    local mine = gravity_mine and entities.get_user_vehicle_as_handle() or nil
    local function lighten(v)
        if not light[v] then
            light[v] = true
            call("gravity_off", function() ENTITY.SET_ENTITY_HAS_GRAVITY(v, false) end)
        end
        local vel = entities.get_velocity(v)
        if vel then entities.set_velocity(v, v3(vel.x, vel.y, vel.z - 9.81 * gravity_share * dt)) end
    end
    for _, v in ipairs(list) do lighten(v) end
    if mine then lighten(mine) end
    return true
end)

-- ============================================================ People
local proot = menu.list(root, "People", {}, "Everyone in range (not you, your bodyguards or who's in your car).")

-- ---- Fun and trouble
local trouble = menu.list(proot, "Trouble", {}, "Kill, burn, blow up, launch, riot.")
menu.action(trouble, "Kill All", {}, "", function()
    say(count_p(function(p) entities.set_health(p, 0) end) .. " killed")
end)
menu.action(trouble, "Explode All", {}, "An explosion on each of them.", function()
    say(count_p(function(p)
        local pos = entities.get_position(p)
        if pos then call("boom", function() FIRE.ADD_EXPLOSION(pos, 0, 1.0, true, false, 0.5) end) end
    end) .. " exploded")
end)
menu.action(trouble, "Set on Fire", {}, "", function()
    say(count_p(function(p) call("fire", function() FIRE.START_ENTITY_FIRE(p, 1.0, 0, 0) end) end) .. " on fire")
end)
menu.action(trouble, "Put Out Fires", {}, "", function()
    count_p(function(p) call("unfire", function() FIRE.STOP_ENTITY_FIRE(p, true, true) end) end)
end)
menu.action(trouble, "Launch", {}, "Everyone goes flying straight up.", function()
    count_p(function(p) entities.set_velocity(p, v3(0.0, 0.0, launch_speed + 0.0)) end)
end)
menu.action(trouble, "Push Away", {}, "Blows everyone away from you.", function()
    count_p(function(p)
        local d = away_from_me(p)
        entities.set_velocity(p, v3(d.x * push_speed, d.y * push_speed, 6.0))
    end)
end)
local riot_me = false
menu.toggle_loop(trouble, "Riot", {}, "Everyone in range draws a gun and fights someone else in range, and keeps at "
    .. "it: new people who come into range join in.", function()
    local list = peds_in_range()
    if #list < 2 and not riot_me then return end
    for i, p in ipairs(list) do
        if entities.exists(p) and (entities.get_health(p) or 0) > 0 then
            make_fighter(p)
            local target
            if riot_me and math.random(4) == 1 then target = me()
            elseif #list > 1 then target = list[((i + math.random(#list - 1) - 1) % #list) + 1] end
            if target and target ~= p and not peds.in_combat_with(p, target) then peds.fight(p, target) end
        end
    end
    util.yield(2000)
end, function()
    fighters = {}
end)
menu.toggle(trouble, "Riot Includes Me", {}, "Rioters may go for you too.", function(on) riot_me = on end, false)
menu.action(trouble, "Everyone Attacks Me", {}, "Everyone in range draws a gun and comes for you.", function()
    local m = me()
    say(count_p(function(p)
        make_fighter(p)
        peds.fight(p, m)
    end) .. " attacking you")
end)
menu.list_select(trouble, "Arm Them With", {}, "Gives everyone in range this weapon kit.", peds.weapon_kits(), 1, function(i)
    local kit = peds.weapon_kits()[i]
    say(count_p(function(p) util.arm_ped(p, kit) end) .. " armed with " .. tostring(kit))
end)
menu.toggle_loop(trouble, "Invincible", {}, "Nobody in range can be hurt.", function()
    each_ped(function(p) entities.set_invincible(p, true) end)
end, function()
    each_ped(function(p) entities.set_invincible(p, false) end)
end)

-- ---- Behaviour
local act = menu.list(proot, "Behaviour", {}, "Hands up, cower, dance, freeze, follow, get out.")
menu.action(act, "Hands Up", {}, "Everyone puts their hands up for 10 seconds.", function()
    local m = me()
    say(count_p(function(p)
        take_over(p)
        call("hands", function() TASK.TASK_HANDS_UP(p, 10000, m, -1, 0) end)
    end) .. " hands up")
end)
menu.action(act, "Cower", {}, "Everyone cowers in fear.", function()
    say(count_p(function(p)
        take_over(p)
        call("cower", function() TASK.TASK_COWER(p, 10000, me(), 0) end)
    end) .. " cowering")
end)
menu.action(act, "Dance / Random Animation", {}, "Each of them plays one of the game's animations.", function()
    say(count_p(function(p) peds.play_random_animation(p) end) .. " playing animations")
end)
menu.toggle_loop(act, "Freeze", {}, "Nobody in range can move.", function()
    each_ped(function(p) entities.freeze(p, true) end)
end, function()
    each_ped(function(p) entities.freeze(p, false) end)
end)
menu.action(act, "Follow Me", {}, "Everyone walks after you.", function()
    local m = me()
    say(count_p(function(p)
        take_over(p)
        call("follow", function() TASK.TASK_GO_TO_ENTITY(p, m, -1, 3.0, 2.0) end)
    end) .. " following")
end)
menu.action(act, "Get Out of Vehicles", {}, "Everyone in a vehicle gets out.", function()
    say(count_p(function(p)
        if peds.vehicle_of(p) then call("leave", function() TASK.TASK_LEAVE_ANY_VEHICLE(p, 0, 0) end) end
    end) .. " told to get out")
end)
menu.action(act, "Calm Down", {}, "Everyone stops what they're doing and goes back to wandering.", function()
    say(count_p(function(p)
        peds.clear_tasks(p, true)
        call("wander", function() TASK.TASK_WANDER_STANDARD(p, 10.0, 10) end)
    end) .. " calmed")
end)
menu.action(act, "Hire All as Bodyguards", {}, "Everyone in range joins your squad (as many as it takes).", function()
    local n = 0
    each_ped(function(p)
        if peds.is_human(p) and peds.hire_bodyguard(p) then n = n + 1 end
    end)
    say(n .. " hired")
end)
menu.action(act, "Delete All", {}, "Removes everyone in range.", function()
    say(count_p(function(p) entities.delete(p) end) .. " deleted")
end)

-- The In Range readout, once a second while the menu is open.
util.create_thread(function()
    while true do
        util.yield(1000)
        if menu.is_open() then
            cache.at.veh, cache.at.ped = 0, 0
            local nv, np = #vehicles_in_range(), #peds_in_range()
            menu.set_value(in_range_ref, nv .. " vehicles, " .. np .. " people")
        end
    end
end)

util.on_stop(function()
    release_all()
    restore_gravity()
end)
