-- Vehicle Theft, as a splitpath-kerosene Lua script. Story mode.
--
-- NPC thieves appear a short way from the nearest vehicles, run
-- up to them, smash the driver's window, drag the driver out (you too, if you let them take yours), hotwire it and
-- drive off.
--
-- How the break-in works: the game's own enter-vehicle task has SmashWindow, ForcedEntry and HotWire states (its
-- state enum, from the 1.0.2.1 metadata). It only uses them on a car whose lock state is 7, "locked but can be
-- damaged" (SET_VEHICLE_DOORS_LOCKED takes 0..20 here; 5, 7 and 20 also set the immobilizer the hotwire clears).
-- An unlocked car (state 1) is just opened, which is what the first version did. TASK_ENTER_VEHICLE's timeout must
-- be -1 or above 0: 0 aborts the task at once (VISE's notes on the native).
--
-- Every timing and flag is a row on the page: change something, then Lua Scripts > Reload Running Scripts, and try
-- again. Debug Log writes what each thief is doing to ViceHook.log.
util.require_natives()

local root = menu.my_root()
menu.set_menu_name(root, "Vehicle Theft")

-- ---- settings ------------------------------------------------------------------------------------------------
local cfg = {
    count = 3,          -- thieves per Steal Nearest Vehicles
    radius = 60,        -- m: how far to look for vehicles
    spawn_dist = 15,    -- m: how far from its car a thief appears
    include_yours = false,
    approach = 1,       -- 1: run to the car, then get in; 2: the enter task from the start (as the original script)
    pace = 2,           -- 1 walk, 2 run, 3 sprint
    door_dist = 4,      -- m: Run Then Enter switches to the enter task this close
    flags = 9,          -- TASK_ENTER_VEHICLE flags: 1 resume if interrupted + 8 jack whoever is in it
    lock = 1,           -- 1 break in (lock state 7), 2 as found, 3 unlocked (lock state 1)
    alarm = true,       -- arm the car's alarm so the break-in sets it off
    smash_after = 15,   -- s at the door with the window still whole before it is broken for them (0: never)
    hotwire = 4,        -- s at the wheel for the hotwire before they drive (0: at once)
    victims_wait = true,
    force_after = 25,   -- s at the door before the seat is forced (0: never)
    stuck_after = 10,   -- s without getting closer before the thief is moved next to the car (0: never)
    give_up = 90,       -- s before a thief that never got in is removed
    armed = false,
    after = 1,          -- 1 drive away, 2 doors locked, 3 drive to you, 4 drive to the waypoint
    speed = 80,         -- km/h
    style = 4,
    debug = false,
}

local STYLES = { 786603, 1074528293, 786468, 2883621 }  -- normal, rushed, avoid traffic, ignore everything
local MAX_THIEVES = 20

-- ---- state ---------------------------------------------------------------------------------------------------
-- A thief: ped, car, stage ("approach", "enter", "hotwire", "drive"), started, task_at (last order), best (closest
-- so far), progress_at (when it last got closer), door_since (at the door since), wheel_at (in the seat since),
-- smashed (the window was broken for it), next_drive.
local thieves = {}
local sending = 0

local function now() return util.seconds() end

local function log(fmt, ...)
    if cfg.debug then util.log(string.format(fmt, ...)) end
end

local function driver_of(car)
    return VEHICLE.GET_PED_IN_VEHICLE_SEAT(car, -1)
end

local function at_wheel(t)
    return entities.exists(t.car) and driver_of(t.car) == t.ped
end

local function dist(a, b)
    local pa, pb = entities.get_position(a), entities.get_position(b)
    if not pa or not pb then return 1e9 end
    return pa:distance(pb)
end

local function ground(pos)
    local z = util.ground_z(pos)
    if z and math.abs(z - pos.z) < 4 then pos.z = z end
    return pos
end

local function targeted(car)
    for _, t in ipairs(thieves) do
        if t.car == car then return true end
    end
    return false
end

-- A random person: not an animal, not police, not a story character.
local people
local function random_person()
    if not people then
        people = {}
        for _, m in ipairs(util.models("peds")) do
            local c = m.category:lower()
            if m.key ~= 0 and m.state >= 0 and not c:find("^animals") and not c:find("^player") and not c:find("^police") then
                people[#people + 1] = m
            end
        end
    end
    while #people > 0 do
        local i = math.random(#people)
        local m = people[i]
        if m.state == 1 or util.is_ped_model(m.key) then return m.key end
        table.remove(people, i)
    end
    return nil
end

-- The nearest vehicles that can be stolen, nearest first.
local function targets(want)
    local here = entities.get_position(players.user_ped())
    if not here then return {} end
    local found = {}
    local function consider(v)
        if v and entities.exists(v) and not ENTITY.IS_ENTITY_DEAD(v) and not targeted(v) then
            local p = entities.get_position(v)
            local d = p and p:distance(here) or 1e9
            if d <= cfg.radius then found[#found + 1] = { d = d, v = v } end
        end
    end
    for _, v in ipairs(entities.nearby_vehicles(cfg.radius, 64)) do consider(v) end
    if cfg.include_yours then consider(entities.get_user_vehicle_as_handle()) end
    table.sort(found, function(a, b) return a.d < b.d end)
    local out = {}
    for i = 1, math.min(want, #found) do out[i] = found[i].v end
    return out
end

-- ---- what a thief is told ----------------------------------------------------------------------------------------
local function go_to_car(t)
    TASK.TASK_GO_TO_ENTITY(t.ped, t.car, -1, cfg.door_dist - 1.5, cfg.pace)
    t.task_at = now()
end

local LOCK_BREAK_IN, LOCK_UNLOCKED = 7, 1

-- The lock the enter task sees. Break In: "locked but can be damaged", so it smashes the window, reaches in and
-- hotwires. A state above 1 that isn't 7 (locked for good) would stop them, so As Found only keeps 0, 1 and 7.
local function set_lock(t)
    if t.smashed then
        VEHICLE.SET_VEHICLE_DOORS_LOCKED(t.car, LOCK_UNLOCKED)  -- the window is gone: open the door from inside
        return
    end
    local found = VEHICLE.GET_VEHICLE_DOOR_LOCK_STATUS(t.car)
    if t.lock_found == nil then t.lock_found = found end
    local want = found
    if cfg.lock == 1 then
        want = LOCK_BREAK_IN
    elseif cfg.lock == 3 or (found ~= 0 and found ~= 1 and found ~= LOCK_BREAK_IN) then
        want = LOCK_UNLOCKED
    end
    if want ~= found then VEHICLE.SET_VEHICLE_DOORS_LOCKED(t.car, want) end
    if cfg.alarm and want == LOCK_BREAK_IN then VEHICLE.SET_VEHICLE_ALARM(t.car, true) end
end

local function enter(t)
    set_lock(t)
    TASK.TASK_ENTER_VEHICLE(t.ped, t.car, -1, -1, cfg.pace, cfg.flags)  -- timeout -1: 0 would abort it
    t.task_at = now()
end

-- Busy getting in: walking to the door, smashing, opening, pulling someone out, sitting down. Never re-order then.
local function getting_in(t)
    return PED.IS_PED_JACKING(t.ped) or PED.IS_PED_GETTING_INTO_A_VEHICLE(t.ped) or PED.IS_PED_ENTERING_ANY_TRANSPORT(t.ped)
end

-- Victims Wait: whoever drives a targeted car brakes and stays put (they still get dragged out).
local function hold_victim(t)
    if not cfg.victims_wait or not entities.exists(t.car) then return end
    local d = driver_of(t.car)
    if not d or d == t.ped or d == players.user_ped() or not entities.exists(d) then return end
    if ENTITY.GET_ENTITY_SPEED(t.car) < 1.0 then return end  -- stopped already: never cut into a jack
    PED.SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(d, true)
    TASK.CLEAR_PED_TASKS(d, false, false)
end

-- No matter what: empty the driver's seat, then put the thief in it.
local function force(t)
    local d = driver_of(t.car)
    if d and d ~= t.ped and entities.exists(d) then
        if d == players.user_ped() then
            TASK.TASK_LEAVE_ANY_VEHICLE(d, 0, 16)
        else
            TASK.CLEAR_PED_TASKS_IMMEDIATELY(d, false, false)
        end
        log("thief: forcing the seat, the driver goes first")
        return
    end
    PED.SET_PED_INTO_VEHICLE(t.ped, t.car, -1)
    log("thief: put in the seat")
end

local function drive(t)
    local speed = cfg.speed / 3.6
    local style = STYLES[cfg.style] or STYLES[4]
    -- Lock states 5/7/20 set the immobilizer; the hotwire should clear it, and this makes sure (the same two calls
    -- as No Key Needed, checked in game), then the engine.
    VEHICLE._0xE0EF4FFB6A7C23C7(t.car, false)
    VEHICLE._0xEF7185CF3B34C7C6(t.car, false)
    VEHICLE.SET_VEHICLE_ENGINE_ON(t.car, true, true, false)
    VEHICLE.SET_VEHICLE_IS_STOLEN(t.car, true)
    if cfg.after == 3 then
        local me = entities.get_position(players.user_ped())
        if me then TASK.TASK_VEHICLE_DRIVE_TO_COORD(t.ped, t.car, me, speed, 0, 0, style, 12.0, -1.0) end
        t.next_drive = now() + 5  -- you move: it re-aims every 5 s
        return
    end
    t.next_drive = nil
    if cfg.after == 4 then
        local wp = util.waypoint()
        if wp then
            TASK.TASK_VEHICLE_DRIVE_TO_COORD(t.ped, t.car, wp, speed, 0, 0, style, 12.0, -1.0)
            return
        end
    end
    TASK.TASK_VEHICLE_DRIVE_WANDER(t.ped, t.car, speed, style, false)
end

-- ---- sending them --------------------------------------------------------------------------------------------------
local function send(want)
    local room = MAX_THIEVES - #thieves - sending
    if room <= 0 then
        util.toast("That's " .. MAX_THIEVES .. " thieves: remove some first")
        return
    end
    want = math.min(want, room)
    local cars = targets(want)
    if #cars == 0 then
        util.toast("No vehicle to steal within " .. cfg.radius .. " m")
        return
    end
    sending = sending + #cars
    local sent = 0
    for _, car in ipairs(cars) do
        local key = random_person()
        if key and entities.exists(car) then
            -- Spawn Distance away in a random direction, on the ground: they come to the car.
            local a = math.random() * 2 * math.pi
            local at = ground(entities.get_offset(car, cfg.spawn_dist * math.cos(a), cfg.spawn_dist * math.sin(a), 0))
            local ped = entities.create_ped(key, at, entities.get_heading(car) or 0)
            if ped and not PED.IS_PED_HUMAN(ped) then
                entities.delete(ped)
                ped = nil
            end
            if ped and entities.exists(car) then
                ENTITY.SET_ENTITY_AS_MISSION_ENTITY(ped, true, true)
                PED.SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(ped, true)  -- no fear, no shock: nothing stops it
                PED.SET_PED_KEEP_TASK(ped, true)
                PED.SET_PED_CAN_BE_KNOCKED_OFF_VEHICLE(ped, 1)
                PED.SET_PED_FLEE_ATTRIBUTES(ped, 0, false)
                local t = { ped = ped, car = car, started = now(), best = 1e9, progress_at = now() }
                if cfg.approach == 1 and dist(ped, car) > cfg.door_dist then
                    t.stage = "approach"
                    go_to_car(t)
                else
                    t.stage = "enter"
                    enter(t)
                end
                hold_victim(t)
                thieves[#thieves + 1] = t
                sent = sent + 1
                log("thief %d: spawned %.1f m from its car, %s", #thieves, dist(ped, car), t.stage)
                if cfg.armed then util.create_thread(util.arm_ped, ped, "Random Gun") end
            end
        end
    end
    sending = sending - #cars
    if sent == 0 then
        util.toast("Couldn't send any thief (see ViceHook.log)")
    elseif sent == 1 then
        util.toast("A thief is going for the nearest car")
    else
        util.toast(sent .. " thieves are going for the nearest cars")
    end
end

local function remove_all(with_cars)
    for _, t in ipairs(thieves) do
        if entities.exists(t.ped) then entities.delete(t.ped) end
        if with_cars and entities.exists(t.car) and t.car ~= entities.get_user_vehicle_as_handle() then entities.delete(t.car) end
    end
    thieves = {}
end

local function let_go()
    for _, t in ipairs(thieves) do
        if entities.exists(t.ped) then entities.set_no_longer_needed(t.ped) end
    end
    thieves = {}
end

-- ---- every half second ---------------------------------------------------------------------------------------------
local function update(t, i)
    local tnow = now()
    if t.stage == "drive" then
        if not at_wheel(t) then  -- thrown out: back to it
            t.stage, t.best, t.progress_at, t.door_since = "approach", 1e9, tnow, nil
            go_to_car(t)
            log("thief %d: lost the car, going back", i)
        elseif t.next_drive and tnow >= t.next_drive then
            drive(t)
        end
        return
    end
    if t.stage == "hotwire" then
        if not at_wheel(t) then
            t.stage, t.wheel_at = "enter", nil
            enter(t)
        elseif tnow - t.wheel_at >= cfg.hotwire then
            t.stage = "drive"
            if cfg.after == 2 then VEHICLE.SET_VEHICLE_DOORS_LOCKED(t.car, 2) end
            drive(t)
            log("thief %d: hotwired, driving", i)
        end
        return
    end
    if at_wheel(t) then
        t.stage, t.wheel_at = "hotwire", tnow
        log("thief %d: at the wheel after %.1f s (lock state was %s, window %s)", i, tnow - t.started,
            tostring(t.lock_found), VEHICLE.IS_VEHICLE_WINDOW_INTACT(t.car, 0) and "whole" or "broken")
        if cfg.hotwire <= 0 then t.wheel_at = tnow - 1 end
        return
    end
    hold_victim(t)
    local d = dist(t.ped, t.car)
    if d < t.best - 0.5 then t.best, t.progress_at = d, tnow end

    if t.stage == "approach" then
        if d <= cfg.door_dist then
            t.stage = "enter"
            enter(t)
            log("thief %d: at the car, getting in (flags %d)", i, cfg.flags)
        elseif tnow - t.task_at > 3 and tnow - t.progress_at > 3 and not PED.IS_PED_RAGDOLL(t.ped) then
            go_to_car(t)  -- not getting closer (the car moved, or the task ended): again
        end
    end

    if d <= cfg.door_dist then
        t.door_since = t.door_since or tnow
        local busy = getting_in(t)
        if cfg.force_after > 0 and tnow - t.door_since > cfg.force_after and not busy then
            force(t)
        elseif not t.smashed and not busy and cfg.lock == 1 and cfg.smash_after > 0 and tnow - t.door_since > cfg.smash_after
            and VEHICLE.IS_VEHICLE_WINDOW_INTACT(t.car, 0) then
            -- The task never broke in: break the driver's window for it, then it opens the door through it.
            VEHICLE.REMOVE_VEHICLE_WINDOW(t.car, 0)
            if cfg.alarm then VEHICLE.SET_VEHICLE_ALARM(t.car, true) end
            t.smashed = true
            enter(t)
            log("thief %d: no break-in after %d s at the door, window broken for it", i, cfg.smash_after)
        elseif t.stage == "enter" and tnow - t.task_at > 6 and not busy then
            enter(t)  -- idle at the door: tell it again
            log("thief %d: idle at the door, told again (task status %d)", i,
                TASK.GET_SCRIPT_TASK_STATUS(t.ped, "SCRIPT_TASK_ENTER_VEHICLE", false))
        end
    else
        t.door_since = nil
        if cfg.stuck_after > 0 and tnow - t.progress_at > cfg.stuck_after then
            -- No closer for a while (fences, water, traffic): next to the car, then on with it.
            entities.teleport(t.ped, ground(entities.get_offset(t.car, -3.5, 0, 0)))
            t.best, t.progress_at = 1e9, tnow
            t.stage = "enter"
            enter(t)
            log("thief %d: stuck %.0f m away, moved next to the car", i, d)
        end
    end
end

util.create_tick_handler(function()
    for i = #thieves, 1, -1 do
        local t = thieves[i]
        local gone = not entities.exists(t.ped) or not entities.exists(t.car)
        local dead = not gone and ENTITY.IS_ENTITY_DEAD(t.ped)
        local wrecked = not gone and ENTITY.IS_ENTITY_DEAD(t.car)
        local gave_up = t.stage ~= "drive" and now() - t.started > cfg.give_up
        if gone or dead or wrecked or gave_up then
            if gave_up then log("thief %d: never got in after %d s, removed", i, cfg.give_up) end
            if not gone and entities.exists(t.ped) then
                if gave_up then entities.delete(t.ped) else entities.set_no_longer_needed(t.ped) end
            end
            table.remove(thieves, i)
        else
            update(t, i)
        end
    end
    util.yield(500)
end)

-- ---- the page ------------------------------------------------------------------------------------------------------
menu.action(root, "Steal Nearest Vehicles", {}, "Thieves appear Spawn Distance from the nearest vehicles, run to them, "
    .. "smash the window, drag out whoever is driving, hotwire it and drive off, no matter what.", function() send(cfg.count) end)
menu.action(root, "Hijack Every Nearby Vehicle", {}, "A thief for every vehicle within the Search Radius (up to "
    .. MAX_THIEVES .. " at a time).", function() send(MAX_THIEVES) end)
menu.slider(root, "Thieves", {}, "How many Steal Nearest Vehicles sends: one per vehicle, nearest first.", 1, 10, cfg.count, 1,
    function(v) cfg.count = v end)
menu.slider(root, "Search Radius", {}, "How far to look for vehicles (m).", 10, 200, cfg.radius, 10, function(v) cfg.radius = v end)
menu.slider(root, "Spawn Distance", {}, "How far from its car each thief appears (m); it comes to the car from there.", 5, 60,
    cfg.spawn_dist, 5, function(v) cfg.spawn_dist = v end)
menu.toggle(root, "Include Your Vehicle", {}, "Your own vehicle can be taken too: you're dragged out if you're in it.",
    function(on) cfg.include_yours = on end, cfg.include_yours)
menu.toggle(root, "Victims Wait", {}, "Whoever drives a targeted car brakes and waits for the thief instead of driving off.",
    function(on) cfg.victims_wait = on end, cfg.victims_wait)
menu.toggle(root, "Armed Thieves", {}, "Each thief carries a random gun.", function(on) cfg.armed = on end, cfg.armed)

local after = menu.list(root, "After the Theft", {}, "What they do with the car.")
menu.list_select(after, "Then", {}, "Drive off; drive off with the doors locked; drive to you; drive to the map waypoint "
    .. "(off when there is none).", { "Drive Away", "Doors Locked", "Drive to You", "Drive to Waypoint" }, cfg.after,
    function(v) cfg.after = v end)
menu.slider(after, "Driving Speed", {}, "km/h", 20, 250, cfg.speed, 10, function(v) cfg.speed = v end)
menu.list_select(after, "Driving Style", {}, "How they treat traffic. Ignore Everything is the original script's.",
    { "Normal", "Rushed", "Avoid Traffic", "Ignore Everything" }, cfg.style, function(v) cfg.style = v end)

local tune = menu.list(root, "How They Steal", {}, "The approach, the enter task's flags and the fallbacks: change them "
    .. "here if thieves don't take the cars the way they should.")
menu.list_select(tune, "Approach", {}, "Run Then Enter: run up to the car, then the enter task at the door. Enter Task Only: "
    .. "the enter task from where they appear, like the original script.", { "Run Then Enter", "Enter Task Only" }, cfg.approach,
    function(v) cfg.approach = v end)
menu.list_select(tune, "Pace", {}, "How they move to the car.", { "Walk", "Run", "Sprint" }, cfg.pace, function(v) cfg.pace = v end)
menu.slider(tune, "Door Distance", {}, "How close Run Then Enter gets before the enter task (m).", 2, 10, cfg.door_dist, 1,
    function(v) cfg.door_dist = v end)
local flags_row
menu.list_select(tune, "Enter Flags", {}, "TASK_ENTER_VEHICLE's flags. 1 resume if interrupted, 8 jack whoever is in it, "
    .. "16 warp into the seat (the original script's 24 = 8 + 16: that's why they appeared inside).",
    { { 9, "Jack, Keep Trying (9)" }, { 8, "Jack (8)" }, { 1, "Polite (1)" }, { 24, "Warp In (24)" }, { 0, "None (0)" } }, cfg.flags,
    function(v)
        cfg.flags = v
        menu.set_value(flags_row, v)
    end)
flags_row = menu.slider(tune, "Enter Flags (Custom)", {}, "Any value: try other bits if the presets don't jack.", 0, 1023,
    cfg.flags, 1, function(v) cfg.flags = v end)
menu.list_select(tune, "Car Lock", {}, "Break In: the car is set to \"locked but can be damaged\" (lock state 7), so they "
    .. "smash the driver's window, reach in, drag out whoever is driving and hotwire it. As Found: the car's own lock (one "
    .. "locked for good is unlocked). Unlocked: they just open the door.", { "Break In", "As Found", "Unlocked" }, cfg.lock,
    function(v) cfg.lock = v end)
menu.toggle(tune, "Car Alarm", {}, "Arm each car's alarm so the break-in sets it off.", function(on) cfg.alarm = on end, cfg.alarm)
menu.slider(tune, "Break Window After", {}, "Seconds at the door with the window still whole before it's broken for them "
    .. "(Break In only; 0: never).", 0, 60, cfg.smash_after, 1, function(v) cfg.smash_after = v end)
menu.slider(tune, "Hotwire Time", {}, "Seconds at the wheel before they drive off, so the hotwire plays (0: at once).", 0, 15,
    cfg.hotwire, 1, function(v) cfg.hotwire = v end)
menu.slider(tune, "Force Seat After", {}, "Seconds at the door, not getting in, before the driver is pulled out and the thief "
    .. "put in the seat (0: never).", 0, 90, cfg.force_after, 1, function(v) cfg.force_after = v end)
menu.slider(tune, "Move When Stuck After", {}, "Seconds without getting any closer before the thief is moved next to the car "
    .. "(0: never).", 0, 60, cfg.stuck_after, 1, function(v) cfg.stuck_after = v end)
menu.slider(tune, "Give Up After", {}, "Seconds before a thief that never got in is removed.", 20, 300, cfg.give_up, 10,
    function(v) cfg.give_up = v end)
menu.toggle(tune, "Debug Log", {}, "Writes each thief's steps to ViceHook.log.", function(on) cfg.debug = on end, cfg.debug)

menu.divider(root, "Thieves")
local status = menu.readonly(root, "Status", "None")
menu.action(root, "Let Them Go", {}, "Stop tracking them: they keep the cars, and the game removes them once you're far away.",
    function() let_go() end)
menu.action(root, "Remove Thieves", {}, "Delete every thief; the cars stay.", function() remove_all(false) end)
menu.action(root, "Remove Thieves and Stolen Cars", {}, "Delete every thief and the car it went for (not one you're in).",
    function() remove_all(true) end)

util.create_tick_handler(function()
    local going, wiring, driving = 0, 0, 0
    for _, t in ipairs(thieves) do
        if t.stage == "drive" then driving = driving + 1
        elseif t.stage == "hotwire" then wiring = wiring + 1
        else going = going + 1 end
    end
    local text = "None"
    if #thieves > 0 then
        text = going .. " breaking in, " .. (wiring > 0 and (wiring .. " hotwiring, ") or "") .. driving .. " driving"
    elseif sending > 0 then text = "Sending..." end
    menu.set_value(status, text)
    util.yield(250)
end)

-- Switching the script off removes its thieves (the cars stay).
util.on_stop(function() remove_all(false) end)
