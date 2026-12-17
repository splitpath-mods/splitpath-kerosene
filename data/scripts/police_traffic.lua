-- Police Traffic: patrol cars driving in ordinary traffic. Raising the game's traffic density alone never brought
-- more police (the police share is the game's own data), so this swaps passing cars for patrol cars: a civilian car
-- well away from you is replaced, in the same place and lane at the same speed, by a police car with an officer at
-- the wheel who drives on with the traffic. Patrols that fall far behind are handed back to the game.
util.require_natives()
math.randomseed(os.time())

local page = menu.list(menu.category("World"), "Police Traffic", {}, "Patrol cars driving in ordinary traffic.")

local function say(msg)
    util.toast(msg)
    util.log("police traffic: " .. msg)
end

local warned = {}
local function call(tag, fn, ...)
    local ok, err = pcall(fn, ...)
    if not ok and not warned[tag] then
        warned[tag] = true
        util.log("police traffic: " .. tag .. ": " .. tostring(err))
    end
    return ok
end

local COP = util.joaat("COP")
local NAMES = {"Light (3)", "Busy (6)", "Heavy (10)", "Swarming (16)"}
local COUNTS = {3, 6, 10, 16}
local level = 2
local min_dist, max_dist, drop_dist = 70, 260, 450

-- Police cars only (not the ones that share a model with a taxi or a civilian car).
local CAR_NAMES = {buffalo6 = true, granger = true, landstalker2 = true, montagne = true, gauntlet4 = true,
                   coquette4 = true}
local cars, cops = nil, nil

local function load_models()
    if cars then return end
    cars, cops = {}, {}
    for _, m in ipairs(util.models("vehicles") or {}) do
        if CAR_NAMES[m.name] and m.key ~= 0 and m.state >= 0 then cars[#cars + 1] = m end
    end
    for _, m in ipairs(util.models("peds") or {}) do
        if m.key ~= 0 and m.state >= 0 and string.find(m.name or "", "policeambient", 1, true) then cops[#cops + 1] = m end
    end
    util.log(string.format("police traffic: %d patrol car model(s), %d officer model(s)", #cars, #cops))
end

local patrols = {}   -- {car, ped}
local now_ref = nil  -- the Patrols Now readout

local function dist(a, b)
    local dx, dy, dz = a.x - b.x, a.y - b.y, a.z - b.z
    return math.sqrt(dx * dx + dy * dy + dz * dz)
end

local function is_police_ped(p)
    local ok, g = pcall(function() return PED.GET_PED_RELATIONSHIP_GROUP_HASH(p) end)
    return ok and g == COP
end

local function driver_of(v)
    local ok, d = pcall(function() return VEHICLE.GET_PED_IN_VEHICLE_SEAT(v, -1) end)
    if ok and d and d ~= 0 and entities.exists(d) then return d end
    return nil
end

local function ours(v)
    for _, p in ipairs(patrols) do if p.car == v then return true end end
    return false
end

-- A moving civilian car with a driver, not yours, between min_dist and max_dist from you.
local function pick_victim()
    local me_pos = entities.get_position(players.user_ped())
    local mine = entities.get_user_vehicle_as_handle()
    if not me_pos then return nil end
    local best = nil
    for _, v in ipairs(entities.nearby_vehicles(max_dist, 64)) do
        if v ~= mine and not ours(v) and entities.exists(v) then
            local pos = entities.get_position(v)
            local d = driver_of(v)
            if pos and d and not is_police_ped(d) and (entities.get_speed(v) or 0) > 3 then
                local d_me = dist(pos, me_pos)
                if d_me >= min_dist and d_me <= max_dist then
                    best = v
                    if math.random() < 0.5 then break end
                end
            end
        end
    end
    return best
end

local function add_patrol()
    load_models()
    if #cars == 0 or #cops == 0 then return false, "no police models in this game build" end
    local v = pick_victim()
    if not v then return false, "no civilian car in range" end
    local pos, heading = entities.get_position(v), entities.get_heading(v)
    local speed = entities.get_speed(v) or 10
    local old_driver = driver_of(v)
    local cm, pm = cars[math.random(#cars)], cops[math.random(#cops)]
    if old_driver then entities.delete(old_driver) end
    entities.delete(v)
    local car = entities.create_vehicle(cm.key, pos, heading)
    if not car then return false, "the patrol car could not be created" end
    local p = entities.create_ped(pm.key, entities.get_offset(car, -2.5, 0, 0), heading)
    if not p then entities.delete(car) return false, "the officer could not be created" end
    if not peds.put_in_vehicle(p, car, -1) then
        entities.delete(p)
        entities.delete(car)
        return false, "the officer could not get in"
    end
    call("cop_group", function() PED.SET_PED_RELATIONSHIP_GROUP_HASH(p, COP) end)
    call("keep", function() PED.SET_PED_KEEP_TASK(p, true) end)
    call("speed", function() VEHICLE.SET_VEHICLE_FORWARD_SPEED(car, math.max(8.0, speed), false) end)
    peds.drive_wander(p, car, 16.0, 786603)
    patrols[#patrols + 1] = {car = car, ped = p}
    util.log(string.format("police traffic: %s swapped in for a passing car (officer %s)", cm.name, pm.name))
    return true
end

local function let_go(pt)
    if pt.ped and entities.exists(pt.ped) then entities.set_no_longer_needed(pt.ped) end
    if pt.car and entities.exists(pt.car) then entities.set_no_longer_needed(pt.car) end
end

local function tidy()
    local me_pos = entities.get_position(players.user_ped())
    local kept = {}
    for _, pt in ipairs(patrols) do
        local alive = entities.exists(pt.car) and entities.exists(pt.ped)
        local pos = alive and entities.get_position(pt.car)
        if alive and pos and me_pos and dist(pos, me_pos) < drop_dist then
            kept[#kept + 1] = pt
        else
            let_go(pt)
        end
    end
    patrols = kept
    if now_ref then menu.set_value(now_ref, tostring(#patrols)) end
end

menu.persist(menu.list_select(page, "Patrols", {}, "How many patrol cars it keeps in the traffic around you.",
    NAMES, 2, function(v) level = v end))

local next_try, last_why = 0, nil
menu.persist(menu.toggle_loop(page, "Police Traffic", {}, "Swaps passing cars for patrol cars until there are as many "
    .. "as Patrols says, and keeps them topped up as you move. Off: the patrols it made are handed back to the game.",
    function()
        local now = util.current_time_millis()
        if now < next_try then return end
        next_try = now + 1500
        tidy()
        if #patrols < (COUNTS[level] or 6) then
            local ok, why = add_patrol()
            if not ok and why ~= last_why then
                util.log("police traffic: " .. why)
                last_why = why
            elseif ok then
                last_why = nil
            end
        end
    end,
    function()
        for _, pt in ipairs(patrols) do let_go(pt) end
        util.log("police traffic: off, " .. #patrols .. " patrol(s) handed back")
        patrols = {}
    end))

menu.action(page, "Remove Patrols", {}, "Deletes the patrol cars this made.", function()
    local n = 0
    for _, pt in ipairs(patrols) do
        if entities.exists(pt.ped) then entities.delete(pt.ped) end
        if entities.exists(pt.car) then entities.delete(pt.car) n = n + 1 end
    end
    patrols = {}
    say(n .. " patrol car(s) removed")
end)

now_ref = menu.readonly(page, "Patrols Now", "0")

util.on_stop(function() for _, pt in ipairs(patrols) do let_go(pt) end end)
