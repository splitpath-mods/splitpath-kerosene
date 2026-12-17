-- Vehicle Controls: doors, windows, locks, lights, engine and tyres of your car, plus launches, slingshots and
-- bringing your last car back to you. Acts on the car you're in, or the last one you drove.
-- Repair, Flip Upright, paint, the speed boost, the dead stop and Indestructible are on the native Vehicles page.
util.require_natives()

local root = menu.list(menu.category("Vehicles"), "Vehicle Controls", {},
    "Doors, windows, locks, lights, engine, tyres and launches for your car (or the last one you drove).")

local function say(msg)
    util.toast(msg)
    util.log("vehicle controls: " .. msg)
end

local warned = {}
local function call(tag, fn, ...)
    local ok, err = pcall(fn, ...)
    if not ok and not warned[tag] then
        warned[tag] = true
        util.log("vehicle controls: " .. tag .. ": " .. tostring(err))
    end
    return ok
end

local function me() return players.user_ped() end

-- The last car you sat in, kept while it exists.
local last_car = nil
local use_last = false

util.create_tick_handler(function()
    local v = entities.get_user_vehicle_as_handle()
    if v then last_car = v end
    return true
end)

local function target()
    local v = entities.get_user_vehicle_as_handle()
    if v and not use_last then return v end
    if last_car and entities.exists(last_car) then return last_car end
    if v then return v end
    return nil
end

-- Runs fn on the target car, or says why it can't.
local function on_car(fn)
    local v = target()
    if not v then
        say(use_last and "No last vehicle yet: drive one first" or "Get in a vehicle first")
        return
    end
    fn(v)
end

local function forward_of(v)
    local p = entities.get_position(v)
    local f = entities.get_offset(v, 0.0, 1.0, 0.0)
    if not p or not f then return v3(0.0, 1.0, 0.0) end
    return v3(f.x - p.x, f.y - p.y, f.z - p.z)
end

menu.list_select(root, "Acts On", {}, "The car you're in, or the last car you drove (even after you got out).",
    {"The Car I'm In", "My Last Car"}, 1, function(i) use_last = (i == 2) end)

-- ============================================================ Repair
-- Engine, body and fuel tank, every tyre, and washed: the car you're in or, with My Last Car, the last one you drove
-- wherever you are.
local WHEELS = {0, 1, 2, 3, 4, 5, 45, 47}
local function repair(v)
    call("fixed", function() VEHICLE.SET_VEHICLE_FIXED(v) end)
    call("engine_hp", function() VEHICLE.SET_VEHICLE_ENGINE_HEALTH(v, 1000.0) end)
    call("body_hp", function() VEHICLE.SET_VEHICLE_BODY_HEALTH(v, 1000.0) end)
    call("tank_hp", function() VEHICLE.SET_VEHICLE_PETROL_TANK_HEALTH(v, 1000.0) end)
    for _, w in ipairs(WHEELS) do call("tyre_fix", function() VEHICLE.SET_VEHICLE_TYRE_FIXED(v, w) end) end
    call("dirt", function() VEHICLE.SET_VEHICLE_DIRT_LEVEL(v, 0.0) end)
    call("wash", function() GRAPHICS.WASH_DECALS_FROM_VEHICLE(v, 1.0) end)
end

menu.action(root, "Repair", {}, "Fixes engine, body, fuel tank and tyres and washes it. With Acts On: My Last Car it "
    .. "works from anywhere, out of the car.", function()
    on_car(function(v)
        repair(v)
        say(v == entities.get_user_vehicle_as_handle() and "Vehicle repaired" or "Last car repaired")
    end)
end)

-- ============================================================ Last car
menu.action(root, "Bring My Last Car", {}, "Puts the last car you drove in front of you, facing your way.", function()
    if not (last_car and entities.exists(last_car)) then return say("No last vehicle yet: drive one first") end
    local at = entities.get_offset(me(), 0.0, 5.0, 0.0)
    if not at then return end
    local gz = util.ground_z(at)
    if gz then at = v3(at.x, at.y, gz + 0.5) end
    entities.set_velocity(last_car, v3(0.0, 0.0, 0.0))
    entities.teleport(last_car, at)
    entities.set_heading(last_car, entities.get_heading(me()))
    call("ground", function() VEHICLE.SET_VEHICLE_ON_GROUND_PROPERLY(last_car, false, 0, false) end)
    say("Last car brought to you")
end)

menu.action(root, "Get Back In My Last Car", {}, "Puts you in the driver's seat of the last car you drove.", function()
    if not (last_car and entities.exists(last_car)) then return say("No last vehicle yet: drive one first") end
    if call("seat", function() PED.SET_PED_INTO_VEHICLE(me(), last_car, -1) end) then say("Back in your last car") end
end)

-- ============================================================ Movement
local mv = menu.list(root, "Movement", {}, "Boost, launch and slingshot the car.")
local boost_speed, launch_speed, sling_speed = 50, 25, 40

menu.slider(mv, "Boost Speed", {}, "Metres per second for Boost Forward (50 is 180 km/h).", 10, 150, 50, 5,
    function(v) boost_speed = v end)
menu.action(mv, "Boost Forward", {}, "Sets the car's forward speed to the boost speed at once.", function()
    on_car(function(v) call("boost", function() VEHICLE.SET_VEHICLE_FORWARD_SPEED(v, boost_speed + 0.0, false) end) end)
end)

menu.slider(mv, "Launch Speed", {}, "Metres per second straight up for Launch.", 5, 100, 25, 5, function(v) launch_speed = v end)
menu.action(mv, "Launch", {}, "Throws the car straight up, keeping its speed along the ground.", function()
    on_car(function(v)
        local vel = entities.get_velocity(v) or v3(0.0, 0.0, 0.0)
        entities.set_velocity(v, v3(vel.x, vel.y, launch_speed + 0.0))
    end)
end)

menu.slider(mv, "Slingshot Speed", {}, "Metres per second for Slingshot.", 10, 120, 40, 5, function(v) sling_speed = v end)
menu.action(mv, "Slingshot", {}, "Flings the car forwards and up at once.", function()
    on_car(function(v)
        local f = forward_of(v)
        entities.set_velocity(v, v3(f.x * sling_speed, f.y * sling_speed, sling_speed * 0.6))
    end)
end)

menu.action(mv, "Hop", {}, "A small jump, about a metre.", function()
    on_car(function(v)
        local vel = entities.get_velocity(v) or v3(0.0, 0.0, 0.0)
        entities.set_velocity(v, v3(vel.x, vel.y, 6.0))
    end)
end)

menu.action(mv, "Reverse Direction", {}, "Turns the car around on the spot, keeping its speed.", function()
    on_car(function(v)
        local speed = entities.get_speed(v) or 0.0
        local h = entities.get_heading(v) or 0.0
        entities.set_heading(v, h + math.pi)
        call("reverse", function() VEHICLE.SET_VEHICLE_FORWARD_SPEED(v, speed + 0.0, false) end)
    end)
end)

-- ============================================================ Doors
local doors = menu.list(root, "Doors", {}, "Open, close or break off each door, the hood and the trunk.")
-- The game's door numbers: 0 front left, 1 rear left, 2 front right, 3 rear right, 4 hood, 5 trunk (checked in game
-- on a two-door: 2 is the passenger door).
local DOORS = {{"Front Left", 0}, {"Front Right", 2}, {"Rear Left", 1}, {"Rear Right", 3}, {"Hood", 4}, {"Trunk", 5}}

local function set_door(v, i, open)
    if open then
        call("door_open", function() VEHICLE.SET_VEHICLE_DOOR_OPEN(v, i, false, false) end)
    else
        call("door_shut", function() VEHICLE.SET_VEHICLE_DOOR_SHUT(v, i, false) end)
    end
end

for _, d in ipairs(DOORS) do
    local name, index = d[1], d[2]
    menu.toggle(doors, name, {}, "Open or close it.", function(on)
        on_car(function(v) set_door(v, index, on) end)
    end, false)
end

menu.action(doors, "Open All", {}, "", function()
    on_car(function(v) for i = 0, 5 do set_door(v, i, true) end end)
end)
menu.action(doors, "Close All", {}, "", function()
    on_car(function(v) call("doors_shut", function() VEHICLE.SET_VEHICLE_DOORS_SHUT(v, false) end) end)
end)
menu.action(doors, "Break Off All Doors", {}, "The doors, hood and trunk fall off onto the road.", function()
    on_car(function(v) for i = 0, 5 do call("door_break", function() VEHICLE.SET_VEHICLE_DOOR_BROKEN(v, i, false) end) end end)
end)
menu.action(doors, "Delete All Doors", {}, "The doors, hood and trunk vanish.", function()
    on_car(function(v) for i = 0, 5 do call("door_delete", function() VEHICLE.SET_VEHICLE_DOOR_BROKEN(v, i, true) end) end end)
end)

-- The game's lock states: 1 unlocked, 2 locked (people can still break in), 4 locked with you kept inside, 10 can't be
-- entered at all. "For me too" also locks it for the player.
local LOCKS = {{"Unlocked", 1, false}, {"Locked (Others)", 2, false}, {"Locked for Me Too", 10, true},
               {"Locked, Keep Me Inside", 4, true}}
local lock_names = {}
for i, l in ipairs(LOCKS) do lock_names[i] = l[1] end

menu.list_select(doors, "Locks", {}, "Locked (Others): people can't open it, you still can. Locked for Me Too: nobody "
    .. "gets in, you included. Keep Me Inside: you can't get out.", lock_names, 1,
    function(i)
        on_car(function(v)
            local l = LOCKS[i]
            call("lock", function() VEHICLE.SET_VEHICLE_DOORS_LOCKED(v, l[2]) end)
            call("lock_players", function() VEHICLE.SET_VEHICLE_DOORS_LOCKED_FOR_ALL_PLAYERS(v, l[3]) end)
            local ok, got = pcall(function() return VEHICLE.GET_VEHICLE_DOOR_LOCK_STATUS(v) end)
            say(l[1] .. " (lock state " .. tostring(ok and got or "?") .. ")")
        end)
    end)

-- ============================================================ Windows
local win = menu.list(root, "Windows", {}, "Roll the windows down or up, or smash them.")
menu.action(win, "Roll Down All", {}, "", function()
    on_car(function(v) call("roll_down", function() VEHICLE.ROLL_DOWN_WINDOWS(v) end) end)
end)
menu.action(win, "Roll Up All", {}, "", function()
    on_car(function(v) for i = 0, 7 do call("roll_up", function() VEHICLE.ROLL_UP_WINDOW(v, i) end) end end)
end)
menu.action(win, "Smash All", {}, "Breaks every window.", function()
    on_car(function(v) for i = 0, 7 do call("smash", function() VEHICLE.REMOVE_VEHICLE_WINDOW(v, i) end) end end)
end)

-- ============================================================ Engine
local eng = menu.list(root, "Engine", {}, "Kill, switch off or keep the engine running.")

menu.toggle_loop(eng, "Engine Off", {}, "Keeps the engine off while this is on.",
    function()
        local v = target()
        if v then call("engine_off", function() VEHICLE.SET_VEHICLE_ENGINE_ON(v, false, true, true) end) end
    end, function()
        local v = target()
        if v then call("engine_on", function() VEHICLE.SET_VEHICLE_ENGINE_ON(v, true, true, false) end) end
    end)

menu.action(eng, "Start Engine", {}, "Starts it at once, no key turn.", function()
    on_car(function(v) call("engine_start", function() VEHICLE.SET_VEHICLE_ENGINE_ON(v, true, true, false) end) end)
end)

menu.toggle(eng, "Keep Running When I Get Out", {}, "The engine stays on after you leave the car.", function(on)
    on_car(function(v) call("keep_on", function() VEHICLE.SET_VEHICLE_KEEP_ENGINE_ON_WHEN_ABANDONED(v, on) end) end)
end, false)

menu.action(eng, "Kill Engine", {}, "Wrecks the engine: it smokes and won't run until repaired.", function()
    on_car(function(v)
        if call("kill_engine", function() VEHICLE.SET_VEHICLE_ENGINE_HEALTH(v, -4000.0) end) then say("Engine killed") end
    end)
end)

menu.action(eng, "Explode", {}, "Blows the car up. Get out first unless you're invincible.", function()
    on_car(function(v) call("explode", function() VEHICLE.EXPLODE_VEHICLE(v, true, false, 0) end) end)
end)

-- ============================================================ Tyres
local tyres = menu.list(root, "Tyres", {}, "Burst the tyres. Repair (above) fixes them.")

menu.action(tyres, "Burst All Tyres", {}, "", function()
    on_car(function(v)
        call("can_burst", function() VEHICLE.SET_VEHICLE_TYRES_CAN_BURST(v, true) end)
        for _, w in ipairs(WHEELS) do call("burst", function() VEHICLE.SET_VEHICLE_TYRE_BURST(v, w, true, 1000.0) end) end
    end)
end)
menu.action(tyres, "Flat Front Tyres", {}, "Only the two front tyres go flat (not off the rim).", function()
    on_car(function(v)
        call("can_burst", function() VEHICLE.SET_VEHICLE_TYRES_CAN_BURST(v, true) end)
        for _, w in ipairs({0, 1}) do call("flat", function() VEHICLE.SET_VEHICLE_TYRE_BURST(v, w, false, 1000.0) end) end
    end)
end)

-- ============================================================ Lights & alarm
local lights = menu.list(root, "Lights & Alarm", {}, "Headlights, hazard lights and the alarm.")

menu.list_select(lights, "Headlights", {}, "Normal: the game decides. Always On / Always Off override it.",
    {"Normal", "Always Off", "Always On"}, 1, function(i)
        on_car(function(v) call("lights", function() VEHICLE.SET_VEHICLE_LIGHTS(v, i - 1) end) end)
    end)

menu.toggle(lights, "Hazard Lights", {}, "Both indicators flash.", function(on)
    on_car(function(v)
        call("hazard_l", function() VEHICLE.SET_VEHICLE_INDICATOR_LIGHTS(v, 0, on) end)
        call("hazard_r", function() VEHICLE.SET_VEHICLE_INDICATOR_LIGHTS(v, 1, on) end)
    end)
end, false)

menu.action(lights, "Arm Alarm", {}, "The alarm goes off when someone breaks in or the car is hit.", function()
    on_car(function(v) if call("alarm", function() VEHICLE.SET_VEHICLE_ALARM(v, true) end) then say("Alarm armed") end end)
end)

menu.toggle(lights, "Mute Horn", {}, "The horn makes no sound.", function(on)
    on_car(function(v) call("horn", function() AUDIO.SET_HORN_ENABLED(v, not on) end) end)
end, false)
