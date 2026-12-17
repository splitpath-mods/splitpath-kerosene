-- Story mode utilities for the world, vehicles and peds.
util.require_natives()
math.randomseed(os.time())

local vehicles = menu.category("Vehicles")

-- A toast that also goes to ViceHook.log, so a test session can be read back afterwards.
local function say(msg)
    util.toast(msg)
    util.log("utilities: " .. msg)
end

local warned = {}
local function call(tag, fn, ...)
    local ok, err = pcall(fn, ...)
    if not ok and not warned[tag] then
        warned[tag] = true
        util.log("utilities: " .. tag .. ": " .. tostring(err))
    end
    return ok
end

local function me() return players.user_ped() end
local function my_car() return entities.get_user_vehicle_as_handle() end

-- ===================================================================== World
local world_page = menu.category("World")
local clear_radius = 100
local continuous = false

menu.slider(world_page, "Clear Radius", {}, "Metres around you.", 10, 500, 100, 10, function(v) clear_radius = v end)

-- World > Clear Area's own sweep (API 5): the game's CLEAR_AREA alone does nothing visible in this game, so this
-- removes what's around you the way the World page does. Keeps you, your cars, bodyguards and story characters.
local function clear_area(r, what)
    return world.clear_area(r, what or 0)
end

menu.action(world_page, "Clear Area", {}, "Remove the peds and vehicles within the clear radius.", function()
    say(clear_area(clear_radius) .. " removed")
end)

menu.action(world_page, "Clear World", {}, "Remove the peds and vehicles as far out as the game has them (about 1 km).", function()
    say(clear_area(1000) .. " removed")
end)

menu.toggle(world_page, "Continuous Clear", {}, "Clear the area again every 1.5 s while this is on.", function(on)
    continuous = on
    util.log("utilities: continuous clear " .. (on and "on" or "off"))
end, false)

menu.action(world_page, "Delete Nearby Vehicles", {}, "Delete the vehicles within the clear radius (yours are kept).", function()
    say(clear_area(clear_radius, 2) .. " vehicle(s) deleted")
end)

menu.action(world_page, "Delete Nearby Peds", {}, "Delete the people within the clear radius (your bodyguards are kept).", function()
    say(clear_area(clear_radius, 1) .. " ped(s) deleted")
end)

local next_clear = 0
util.create_tick_handler(function()
    if continuous and util.current_time_millis() >= next_clear then
        next_clear = util.current_time_millis() + 1500
        clear_area(clear_radius)
    end
    return true
end)

-- Nearby Vehicles moved to World > Area Effects (area_effects.lua), with a radius of its own.

-- ================================================================== My vehicle
local mine = menu.list(vehicles, "My Vehicle", {}, "Acts on the car you are driving.")
local top_speed = 200

menu.toggle_loop(mine, "Invisible", {}, "Your car is not drawn.",
    function()
        local v = my_car()
        if v then call("invisible", function() ENTITY.SET_ENTITY_VISIBLE(v, false) end) end
    end, function()
        local v = my_car()
        if v then call("visible", function() ENTITY.SET_ENTITY_VISIBLE(v, true) end) end
    end)

menu.slider(mine, "Top Speed", {}, "Engine power multiplier-ish, 1 to 2000.", 1, 2000, 200, 50, function(v) top_speed = v end)

menu.toggle_loop(mine, "Apply Top Speed", {}, "Keeps the slider's top speed on the car you are in.",
    function()
        local v = my_car()
        if v then call("top_speed", function() VEHICLE.MODIFY_VEHICLE_TOP_SPEED(v, top_speed) end) end
    end)

menu.slider(mine, "Dirt Level", {}, "0 clean, 15 filthy.", 0, 15, 0, 1, function(v)
        local car = my_car()
        if car then call("dirt", function() VEHICLE.SET_VEHICLE_DIRT_LEVEL(car, v) end) end
end)

-- ================================================================== Nearby peds
local ppl = menu.list(menu.category("Peds"), "Nearby Peds", {}, "Fill a car, start a fight, get arrested.")

local function random_human_model()
    local list = util.models("peds")
    if not list or #list == 0 then return "s_m_x_aa_privatesecurityhighend_00" end
    for _ = 1, 60 do
        local m = list[math.random(#list)]
        if m and m.state >= 0 then
            local name = tostring(m.name or "")
            local cat = string.lower(tostring(m.category or ""))
            if string.sub(name, 1, 3) ~= "cs_" and not string.find(cat, "animal", 1, true) then
                return name
            end
        end
    end
    return "s_m_x_aa_privatesecurityhighend_00"
end

menu.action(ppl, "Fill My Car With Peds", {}, "Puts nearby people in every free seat of your car.", function()
    local v = my_car()
    if not v then return say("Get in a car first") end
    local m = me()
    local seated = 0
    for _, p in ipairs(entities.nearby_peds(60, 32)) do
        if not VEHICLE.ARE_ANY_VEHICLE_SEATS_FREE(v, false) then break end
        if p ~= m and entities.exists(p) then
            for seat = 0, 7 do
                if VEHICLE.IS_VEHICLE_SEAT_FREE(v, seat) then
                    if call("seat_ped", function() PED.SET_PED_INTO_VEHICLE(p, v, seat) end) then
                        local ped = p
                        call("seat_block", function() PED.SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(ped, true) end)
                        seated = seated + 1
                    end
                    break
                end
            end
        end
    end
    say(seated .. " ped(s) put in the car")
end)

menu.action(ppl, "Ambush: 5 Attackers", {}, "Spawn five armed attackers around you.", function()
    local m = me()
    local pos = entities.get_position(m)
    local heading = entities.get_heading(m)
    local made = 0
    for i = 1, 5 do
        local ang = (i / 5.0) * math.pi * 2.0
        local at = v3(pos.x + math.cos(ang) * 9.0, pos.y + math.sin(ang) * 9.0, pos.z)
        local ped = entities.create_ped(random_human_model(), at, heading)
        if ped then
            util.arm_ped(ped, "Melee")
            call("ambush_block", function() PED.SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(ped, true) end)
            call("ambush_always", function() PED.SET_PED_COMBAT_ATTRIBUTES(ped, 46, true) end)
            call("ambush_keep", function() PED.SET_PED_KEEP_TASK(ped, true) end)
            call("ambush_task", function() TASK.TASK_COMBAT_PED(ped, m, 0, 16) end)
            made = made + 1
        end
    end
    say(made .. " attacker(s) spawned")
end)

menu.action(ppl, "Tell Nearby Peds to Arrest Me", {}, "Experimental: every nearby ped is told to arrest you.", function()
    local m = me()
    local n = 0
    for _, p in ipairs(entities.nearby_peds(40, 32)) do
        if p ~= m and entities.exists(p) then
            call("arrest_always", function() PED.SET_PED_COMBAT_ATTRIBUTES(p, 46, true) end)
            call("arrest_keep", function() PED.SET_PED_KEEP_TASK(p, true) end)
            if call("arrest", function() TASK.TASK_ARREST_PED(p, m) end) then n = n + 1 end
        end
    end
    say(n .. " ped(s) told to arrest you")
end)
