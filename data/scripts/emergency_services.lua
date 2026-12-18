-- Emergency Services: call police, SWAT, paramedics, firefighters, the military or the coast guard to you or to your
-- waypoint. Each unit is a crew in a service vehicle that drives (or flies) in from a distance and then does its job:
-- police and soldiers deal with you as Response says, paramedics patch you up, firefighters put out the fires around them.
--
-- GTA VI's own dispatch types (the game's DispatchType enum): police car, police helicopter, fire department, SWAT car,
-- ambulance, police riders, roadblock, SWAT helicopter, police boat, on foot and police dogs. The units below cover them,
-- plus military ones. The game's own law response is under Game Dispatch: wanted stars, and law incidents made with the
-- game's incident natives (three creators that return an incident id DELETE_INCIDENT takes, read from the game code).
util.require_natives()
math.randomseed(os.time())

local root = menu.list(menu.category("World"), "Emergency Services", {},
    "Call police, SWAT, paramedics, firefighters, the military or the coast guard.")

local function say(msg)
    util.toast(msg)
    util.log("emergency services: " .. msg)
end

local warned = {}
local function call(tag, fn, ...)
    local ok, err = pcall(fn, ...)
    if not ok and not warned[tag] then
        warned[tag] = true
        util.log("emergency services: " .. tag .. ": " .. tostring(err))
    end
    return ok
end

local function me() return players.user_ped() end
local function pos_of(e) return entities.get_position(e) end
local function dist2d(a, b)
    local dx, dy = a.x - b.x, a.y - b.y
    return math.sqrt(dx * dx + dy * dy)
end
-- The heading that faces from a to b (0 is north, counter-clockwise, as entities.get_heading).
local function face(a, b) return math.atan(-(b.x - a.x), b.y - a.y) end

-- ---- settings ----------------------------------------------------------------------------------------------------
local RESPONSES = {"Respond", "Back Me Up", "Come For Me"}
local response = 1          -- 1 neutral, 2 on your side, 3 after you
local dest_mode = 1         -- 1 you, 2 the waypoint
local DISTANCES = {"Close (70 m)", "Nearby (140 m)", "Far (250 m)"}
local DIST_M = {70, 140, 250}
local distance = 2
local code3 = true          -- fast driving through red lights
local sirens = false        -- experimental native
local on_scene_s = 180      -- then the unit is handed back to the game
local MAX_UNITS = 8

local NORMAL_STYLE, RUSH_STYLE = 786603, 1074528293
local MISSION_GOTO = 4

-- ---- models ------------------------------------------------------------------------------------------------------
local ped_pool = {}
local function peds_matching(tag, ...)
    if ped_pool[tag] then return ped_pool[tag] end
    local wants, out = {...}, {}
    for _, m in ipairs(util.models("peds") or {}) do
        local n = m.name or ""
        if m.key ~= 0 and m.state >= 0 then
            for _, w in ipairs(wants) do
                if string.find(n, w, 1, true) then out[#out + 1] = n break end
            end
        end
    end
    ped_pool[tag] = out
    return out
end
local function pick(list, fallback)
    if list and #list > 0 then return list[math.random(#list)] end
    return fallback
end

-- Each service: its vehicles ({model, preset} pairs: a GTA VI police car is the plain model with its police preset),
-- its crew models, how many, the weapon kit and how the unit arrives.
local SERVICES = {
    police = {label = "Police", air = false, crew = 2, kit = "Gun + Sidearm", cop = true,
        cars = {{"buffalo6", 0x845C4327}, {"stanierg2", 0x8BDE041C}, {"granger", 0xF6263CCA}, {"landstalker2", 0x82D4A58C}},
        peds = function() return peds_matching("police", "policeambient") end, fallback = "s_m_x_aa_securityguard_00"},
    swat = {label = "SWAT", air = false, crew = 4, kit = "Assault", cop = true,
        cars = {{"riot"}, {"brigade", 0x86A3B6ED}},
        peds = function() return peds_matching("swat", "tacticalheavy", "tacticallight", "armoredswat") end,
        fallback = "s_m_x_aa_armoredswat_00"},
    police_heli = {label = "Police Helicopter", air = true, crew = 3, kit = "Gun + Sidearm", cop = true, circle = true,
        cars = {{"polmav"}}, peds = function() return peds_matching("police", "policeambient") end,
        fallback = "s_m_x_aa_securityguard_00"},
    swat_heli = {label = "SWAT Helicopter", air = true, crew = 4, kit = "Assault", cop = true, rappel = true,
        cars = {{"polmav"}, {"buzzard", 0xFB5578D8}},
        peds = function() return peds_matching("swat", "tacticalheavy", "tacticallight", "armoredswat") end,
        fallback = "s_m_x_aa_armoredswat_00"},
    ambulance = {label = "Paramedics", air = false, crew = 2, medic = true,
        cars = {{"ambulance"}, {"ambulance2", 0xFA358EC9}},
        peds = function() return peds_matching("emt", "_emt_") end, fallback = "s_m_x_aa_emt_00"},
    fire = {label = "Fire Department", air = false, crew = 4, firefighter = true,
        cars = {{"firetruk2"}},
        peds = function() return peds_matching("fire", "firefighteruniform", "firefighterstation") end,
        fallback = "s_m_x_lc_firefighteruniform_00"},
    army = {label = "Military Patrol", air = false, crew = 4, kit = "Assault",
        cars = {{"patriot3", 0x17F1455E}, {"apc"}},
        peds = function() return peds_matching("army", "navycombat", "elitecoastguardheavy", "elitecoastguardlight") end,
        fallback = "s_m_x_aa_navycombat_00"},
    army_heli = {label = "Military Helicopter", air = true, crew = 4, kit = "Assault", rappel = true,
        cars = {{"valkyrie"}, {"cargobob"}},
        peds = function() return peds_matching("army", "navycombat", "elitecoastguardheavy", "elitecoastguardlight") end,
        fallback = "s_m_x_aa_navycombat_00"},
    tank = {label = "Tank", air = false, crew = 1, kit = "Heavy", cars = {{"rhino"}},
        peds = function() return peds_matching("army", "navycombat") end, fallback = "s_m_x_aa_navycombat_00"},
    coast = {label = "Coast Guard", air = false, crew = 2, kit = "Gun + Sidearm",
        cars = {{"granger3600lx", 0x09BB8533}},
        peds = function() return peds_matching("coast", "_coastguard_", "coastguardtactical") end,
        fallback = "s_m_x_aa_coastguard_00"},
}

-- ---- road positions ----------------------------------------------------------------------------------------------
local node_pos = memory.alloc(32)
local node_hdg = memory.alloc(16)
local function road_near(p)
    local ok, found = pcall(PATHFIND.GET_CLOSEST_VEHICLE_NODE_WITH_HEADING, p, node_pos, node_hdg, 1, 3.0, false)
    if not ok or not found then return nil end
    local x, y, z = memory.read_float(node_pos, 0), memory.read_float(node_pos, 4), memory.read_float(node_pos, 8)
    if x ~= x or y ~= y or z ~= z then return nil end  -- NaN
    return v3(x, y, z)
end
-- A road point about `d` metres from `target`, tried in a few directions.
local function spawn_point(target, d)
    local base = math.random() * math.pi * 2
    for i = 0, 7 do
        local a = base + i * (math.pi / 4)
        local probe = v3(target.x + math.cos(a) * d, target.y + math.sin(a) * d, target.z)
        local node = road_near(probe)
        if node and dist2d(node, target) > d * 0.5 then return node end
    end
    local probe = v3(target.x + math.cos(base) * d, target.y + math.sin(base) * d, target.z)
    local z = util.ground_z(probe)
    if z then probe.z = z end
    return probe
end

local function destination()
    if dest_mode == 2 then
        local wp = util.waypoint()
        if not wp then return nil, "Set a waypoint first" end
        local z = util.ground_z(wp)
        if z then wp.z = z elseif wp.z == 0 then wp.z = pos_of(me()).z end
        return wp
    end
    return pos_of(me())
end

-- ---- units -------------------------------------------------------------------------------------------------------
local units = {}   -- {svc, car, crew = {peds}, state, born, arrived_at, target, fixed, mode, next_order, last_pos, still}
local count_ref

local function ours(p)
    for _, u in ipairs(units) do
        for _, c in ipairs(u.crew) do if c == p then return true end end
    end
    return false
end

local function release(u)
    for _, p in ipairs(u.crew) do if entities.exists(p) then entities.set_no_longer_needed(p) end end
    if u.car and entities.exists(u.car) then entities.set_no_longer_needed(u.car) end
end

local function delete_unit(u)
    for _, p in ipairs(u.crew) do if entities.exists(p) then entities.delete(p) end end
    if u.car and entities.exists(u.car) then entities.delete(u.car) end
end

local function refresh_count()
    if count_ref then menu.set_value(count_ref, tostring(#units)) end
end

local function make_vehicle(svc, at, heading)
    for _ = 1, #svc.cars do
        local c = svc.cars[math.random(#svc.cars)]
        local car = entities.create_vehicle(c[1], at, heading)
        if car then
            if c[2] then call("preset", function() _UNNAMED._APPLY_VEHICLE_PRESET_BY_HASH(car, c[2]) end) end
            return car, c[1]
        end
    end
    return nil
end

local function crew_up(svc, car, heading)
    local crew, models = {}, svc.peds()
    for seat = -1, svc.crew - 2 do
        local model = pick(models, svc.fallback)
        local p = entities.create_ped(model, entities.get_offset(car, -2.5, 0, 0), heading)
        if not p then break end
        if not peds.put_in_vehicle(p, car, seat) then
            entities.delete(p)
            if seat == -1 then return crew end
            break
        end
        if svc.cop then call("cop_group", function() PED.SET_PED_RELATIONSHIP_GROUP_HASH(p, util.joaat("COP")) end) end
        call("keep", function() PED.SET_PED_KEEP_TASK(p, true) end)
        call("calm", function() PED.SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(p, true) end)
        if svc.kit then util.arm_ped(p, svc.kit) end
        crew[#crew + 1] = p
    end
    return crew
end

local function order_drive(u)
    local driver = u.crew[1]
    if not driver or not entities.exists(driver) then return end
    if u.svc.air then
        local dest = v3(u.target.x, u.target.y, u.target.z + 25)
        call("heli", function()
            TASK.TASK_HELI_MISSION(driver, u.car, nil, nil, dest, MISSION_GOTO, 35.0, 15.0, -1.0, 120, 25.0, 0,
                v3(0, 0, 0), v3(0, 0, 0))
        end)
    else
        peds.drive_to(driver, u.car, u.target, code3 and 28.0 or 17.0, code3 and RUSH_STYLE or NORMAL_STYLE)
    end
    u.last_target = v3(u.target.x, u.target.y, u.target.z)
end

local function call_unit(key)
    local svc = SERVICES[key]
    local target, why = destination()
    if not target then return say(why) end
    if #units >= MAX_UNITS then
        local old = table.remove(units, 1)
        release(old)
    end
    local d = DIST_M[distance]
    local at, heading
    if svc.air then
        local a = math.random() * math.pi * 2
        at = v3(target.x + math.cos(a) * (d + 100), target.y + math.sin(a) * (d + 100), target.z + 70)
    else
        at = spawn_point(target, d)
    end
    heading = face(at, target)
    local car, model = make_vehicle(svc, at, heading)
    if not car then return say(svc.label .. ": the vehicle could not be created") end
    local crew = crew_up(svc, car, heading)
    if #crew == 0 then
        entities.delete(car)
        return say(svc.label .. ": the crew could not be created")
    end
    call("engine", function() VEHICLE.SET_VEHICLE_ENGINE_ON(car, true, true, false) end)
    if svc.air then call("lift", function() VEHICLE.SET_VEHICLE_FORWARD_SPEED(car, 20.0, false) end) end
    if sirens and not svc.air then
        call("siren", function() VEHICLE._SET_EMERGENCY_VEHICLE_SIREN_STATE(car, 1, 1, 1) end)
    end
    local u = {svc = svc, key = key, car = car, crew = crew, state = "en_route", born = util.seconds(), target = target,
               fixed = dest_mode == 2, mode = response, next_order = 0, still = 0}
    units[#units + 1] = u
    order_drive(u)
    refresh_count()
    util.log(string.format("emergency services: %s (%s, %d crew) from %.0f m", svc.label, model, #crew, dist2d(at, target)))
    say(svc.label .. " on the way" .. (dest_mode == 2 and " to your waypoint" or ""))
end

-- ---- on scene ----------------------------------------------------------------------------------------------------
local function heal_me()
    local m = me()
    local ok, max = pcall(ENTITY.GET_ENTITY_MAX_HEALTH, m, false)
    if ok and max and max > 0 then entities.set_health(m, max) end
end

local fire_buf = memory.alloc(32)
local function closest_fire(near)
    local ok, found = pcall(FIRE.GET_CLOSEST_FIRE_POS, fire_buf, near)
    if not ok or not found then return nil end
    return v3(memory.read_float(fire_buf, 0), memory.read_float(fire_buf, 4), memory.read_float(fire_buf, 8))
end

local function attackers_of(m)
    local out = {}
    for _, q in ipairs(entities.nearby_peds(90, 40)) do
        if q ~= m and entities.exists(q) and not ours(q) then
            local ok, fighting = pcall(PED.IS_PED_IN_COMBAT, q, m)
            if ok and fighting then out[#out + 1] = q end
        end
    end
    return out
end

local function get_out(u)
    for i, p in ipairs(u.crew) do
        if entities.exists(p) then
            call("unblock", function() PED.SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(p, false) end)
            if u.svc.air then
                if i > 1 and u.svc.rappel then call("rappel", function() TASK.TASK_RAPPEL_FROM_HELI(p, 10.0) end) end
            elseif not (u.key == "tank" and u.mode ~= 1) then
                call("leave", function() TASK.TASK_LEAVE_ANY_VEHICLE(p, 0, 0) end)
            end
        end
    end
    local pilot = u.crew[1]
    if u.svc.air and pilot and entities.exists(pilot) then
        -- the helicopter stays overhead: circling you, or holding over the scene
        call("chase", function() TASK.TASK_HELI_CHASE(pilot, me(), v3(0, 0, 35)) end)
    end
end

-- One order per crew member, every few seconds, by service and Response.
local function work(u, now)
    local m = me()
    local mpos = pos_of(m)
    local enemies = (u.mode == 2) and attackers_of(m) or nil
    for i, p in ipairs(u.crew) do
        local flying = u.svc.air and (i == 1 or not u.svc.rappel)
        if entities.exists(p) and not flying then
            local pp = pos_of(p)
            if u.mode == 3 and (u.svc.cop or u.svc.kit) then
                if u.svc.cop then
                    call("arrest", function() TASK.TASK_ARREST_PED(p, m) end)
                else
                    peds.fight(p, m)
                end
            elseif u.svc.medic then
                if pp and dist2d(pp, mpos) > 3 then
                    call("walk", function() TASK.TASK_GO_TO_ENTITY(p, m, -1, 1.5, 2.0) end)
                elseif not u.healed then
                    u.healed = true
                    heal_me()
                    say("Paramedics patched you up")
                end
            elseif u.svc.firefighter then
                local f = closest_fire(pp or mpos)
                if f and pp and dist2d(f, pp) < 60 then
                    call("to_fire", function() TASK.TASK_GO_TO_COORD_ANY_MEANS(p, f, 2.0, nil, false, 0, -1.0) end)
                    if dist2d(f, pp) < 15 then
                        call("douse", function() FIRE.STOP_FIRE_IN_RANGE(f, 8.0) end)
                        u.doused = (u.doused or 0) + 1
                    end
                elseif pp and dist2d(pp, mpos) > 12 then
                    call("walk", function() TASK.TASK_GO_TO_ENTITY(p, m, -1, 6.0, 1.0) end)
                end
            elseif u.mode == 2 then
                peds.ally(p)
                if enemies and #enemies > 0 then
                    peds.fight(p, enemies[(i - 1) % #enemies + 1])
                elseif pp and dist2d(pp, mpos) > 10 then
                    call("follow", function() TASK.TASK_GO_TO_ENTITY(p, m, -1, 4.0, 2.0) end)
                end
            else
                if pp and dist2d(pp, u.target) > 15 then
                    call("go", function() TASK.TASK_GO_TO_COORD_ANY_MEANS(p, u.target, 2.0, nil, false, 0, -1.0) end)
                else
                    call("guard", function() TASK.TASK_GUARD_CURRENT_POSITION(p, 12.0, 12.0, true) end)
                end
            end
        end
    end
end

local function step(u, now)
    local car_ok = u.car and entities.exists(u.car)
    local alive = 0
    for _, p in ipairs(u.crew) do if entities.exists(p) then alive = alive + 1 end end
    if alive == 0 then return false end
    if not u.fixed then u.target = pos_of(me()) or u.target end

    if u.state == "en_route" then
        local cpos = car_ok and pos_of(u.car)
        if not cpos then u.state = "on_scene" u.arrived_at = now u.next_order = now + 2 get_out(u) return true end
        local d = dist2d(cpos, u.target)
        if d < (u.svc.air and 35 or 28) or now - u.born > 120 then
            u.state = "on_scene"
            u.arrived_at = now
            get_out(u)
            util.log(string.format("emergency services: %s on scene (%.0f m, %.0f s)", u.svc.label, d, now - u.born))
            u.next_order = now + (u.svc.air and 9 or 2)  -- let them get out (or rope down) first
            if u.svc.medic then say("Paramedics have arrived") end
            return true
        end
        if (entities.get_speed(u.car) or 0) < 1.0 then u.still = u.still + 1 else u.still = 0 end
        local moved = u.last_target and dist2d(u.last_target, u.target) or 999
        if u.still >= 16 and d < 140 and not u.svc.air then
            u.state = "on_scene"   -- stuck in traffic close by: the rest of the way on foot
            u.arrived_at = now
            u.next_order = now + 2
            get_out(u)
            return true
        end
        if moved > 30 or u.still == 10 then order_drive(u) end
        return true
    end

    if now >= u.next_order then
        u.next_order = now + 3
        work(u, now)
    end
    if now - (u.arrived_at or now) > on_scene_s then
        util.log("emergency services: " .. u.svc.label .. " back to the game after its time on scene")
        return false
    end
    local mpos = pos_of(me())
    local cpos = car_ok and pos_of(u.car)
    if mpos and cpos and dist2d(mpos, cpos) > 500 then return false end
    return true
end

util.create_thread(function()
    while true do
        util.yield(500)
        if #units > 0 then
            local now = util.seconds()
            local kept = {}
            for _, u in ipairs(units) do
                local ok, keep = pcall(step, u, now)
                if not ok then util.log("emergency services: " .. tostring(keep)) keep = false end
                if keep then kept[#kept + 1] = u else release(u) end
            end
            units = kept
            refresh_count()
        end
    end
end)

-- ---- roadblock ---------------------------------------------------------------------------------------------------
local function roadblock()
    local m = me()
    local h = entities.get_heading(m)
    local ahead = entities.get_offset(m, 0, 60, 0)
    local spot = road_near(ahead) or ahead
    local svc = SERVICES.police
    local made = 0
    for i = 0, 1 do
        local side = (i == 0) and -2.8 or 2.8
        local at = v3(spot.x + math.cos(h) * side, spot.y + math.sin(h) * side, spot.z)
        local car = make_vehicle(svc, at, h + math.pi / 2)
        if car then
            local crew = {}
            for k = 1, 2 do
                local p = entities.create_ped(pick(svc.peds(), svc.fallback),
                    entities.get_offset(car, (k == 1) and -2.0 or 2.0, -3.0, 0), h + math.pi)
                if p then
                    call("cop_group", function() PED.SET_PED_RELATIONSHIP_GROUP_HASH(p, util.joaat("COP")) end)
                    call("keep", function() PED.SET_PED_KEEP_TASK(p, true) end)
                    util.arm_ped(p, svc.kit)
                    crew[#crew + 1] = p
                end
            end
            if sirens then call("siren", function() VEHICLE._SET_EMERGENCY_VEHICLE_SIREN_STATE(car, 1, 1, 1) end) end
            local now = util.seconds()
            units[#units + 1] = {svc = svc, key = "roadblock", car = car, crew = crew, state = "on_scene", born = now,
                                 arrived_at = now, target = spot, fixed = true, mode = response, next_order = 0, still = 0}
            made = made + 1
        end
    end
    refresh_count()
    if made == 0 then return say("Roadblock: the cars could not be created") end
    say("Roadblock set up 60 m ahead")
end

-- ---- menu: call --------------------------------------------------------------------------------------------------
local calls = menu.list(root, "Call a Unit", {}, "Police, SWAT, paramedics, firefighters, military, coast guard.")
menu.divider(calls, "Police")
menu.action(calls, "Police Patrol", {}, "A patrol car with two officers.", function() call_unit("police") end)
menu.action(calls, "Police Backup (3 Cars)", {}, "Three patrol cars at once.", function()
    for _ = 1, 3 do call_unit("police") end
end)
menu.action(calls, "Police Helicopter", {}, "A police helicopter that comes and circles over you.",
    function() call_unit("police_heli") end)
menu.action(calls, "Roadblock", {}, "Two patrol cars parked across the road 60 m ahead of you, officers beside them.",
    roadblock)
menu.divider(calls, "SWAT")
menu.action(calls, "SWAT Team", {}, "An armoured van with four SWAT officers.", function() call_unit("swat") end)
menu.action(calls, "SWAT Helicopter", {}, "A helicopter whose SWAT team ropes down to you.",
    function() call_unit("swat_heli") end)
menu.divider(calls, "Fire & Medical")
menu.action(calls, "Ambulance", {}, "Two paramedics; they walk up to you and heal you.", function() call_unit("ambulance") end)
menu.action(calls, "Fire Department", {}, "A fire engine; the firefighters put out the fires around them.",
    function() call_unit("fire") end)
menu.divider(calls, "Military")
menu.action(calls, "Military Patrol", {}, "A military vehicle with four soldiers.", function() call_unit("army") end)
menu.action(calls, "Military Helicopter", {}, "A military helicopter whose soldiers rope down.",
    function() call_unit("army_heli") end)
menu.action(calls, "Tank", {}, "A tank with a soldier at the controls.", function() call_unit("tank") end)
menu.action(calls, "Coast Guard", {}, "A coast guard truck with two crew.", function() call_unit("coast") end)

-- ---- menu: options -----------------------------------------------------------------------------------------------
local opts = menu.list(root, "Options", {}, "How units respond and where they go.")
menu.persist(menu.list_select(opts, "Response", {}, "Respond: they come and secure the scene. Back Me Up: they're on "
    .. "your side and fight whoever fights you. Come For Me: police try to arrest you, soldiers attack.",
    RESPONSES, response, function(v) response = v end))
menu.persist(menu.list_select(opts, "Send To", {}, "You (they follow you as you move) or your map waypoint.",
    {"Me", "Waypoint"}, dest_mode, function(v) dest_mode = v end))
menu.persist(menu.list_select(opts, "Arrive From", {}, "How far away units start.", DISTANCES, distance,
    function(v) distance = v end))
menu.persist(menu.toggle(opts, "Code 3 Driving", {}, "Drive fast and run red lights. Off: normal traffic driving.",
    function(on) code3 = on end, code3))
menu.persist(menu.toggle(opts, "Sirens (Experimental)", {}, "Try to switch sirens on with an unchecked native. A police "
    .. "car's siren in GTA VI comes with its parts, so this may do nothing.", function(on) sirens = on end, sirens))
menu.persist(menu.slider(opts, "Time On Scene (s)", {}, "How long a unit stays once it has arrived, then it is handed "
    .. "back to the game.", 30, 900, on_scene_s, 30, function(v) on_scene_s = v end))

-- ---- menu: game dispatch -----------------------------------------------------------------------------------------
local game = menu.list(root, "Game Dispatch", {}, "The game's own police response: wanted stars and law incidents.")
menu.action(game, "Report Me (1 Star)", {}, "The game's police come for you, as for a minor crime.", function()
    call("raise1", function() PLAYER.VI_RAISE_PLAYER_WANTED_LEVEL(me(), 1) end)
end)
menu.action(game, "Report Me (3 Stars)", {}, "A full police response: cars, helicopter, roadblocks.", function()
    call("raise3", function() PLAYER.VI_RAISE_PLAYER_WANTED_LEVEL(me(), 3) end)
end)
menu.action(game, "Report Me (5 Stars)", {}, "Everything the game has.", function()
    call("raise5", function() PLAYER.VI_RAISE_PLAYER_WANTED_LEVEL(me(), 5) end)
end)

local incidents = {}
local incident_type = 0
local inc_ref
local function refresh_incidents()
    local kept = {}
    for _, id in ipairs(incidents) do
        local ok, valid = pcall(MISC.IS_INCIDENT_VALID, id, false)
        if ok and valid then kept[#kept + 1] = id end
    end
    incidents = kept
    if inc_ref then menu.set_value(inc_ref, tostring(#incidents)) end
end
local function took(label, id)
    if type(id) == "number" and id >= 0 then
        incidents[#incidents + 1] = id
        refresh_incidents()
        util.log(string.format("emergency services: %s: incident %d (type 0x%08X)", label, id, incident_type))
        say(label .. ": incident " .. id .. " created")
    else
        util.log(string.format("emergency services: %s: refused (%s, type 0x%08X)", label, tostring(id), incident_type))
        say(label .. ": the game refused it")
    end
end

local on_ped = util.native(0x4E6568CC610F8304, "Eii", "i")
menu.text_input(game, "Incident Type (Experimental)", {}, "0 for the game's default, or a crime/response name or 0x "
    .. "hash to try. The game refuses a type it doesn't know.", function(text)
    text = (text or ""):match("^%s*(.-)%s*$")
    if text == "" or text == "0" then incident_type = 0
    elseif text:match("^0[xX]%x+$") then incident_type = tonumber(text:sub(3), 16)
    else incident_type = util.joaat(text) end
    say(string.format("Incident type 0x%08X", incident_type))
end, "0")
menu.action(game, "Law Incident Here (Experimental)", {}, "Ask the game's law to respond to where you are.",
    function()
        local ok, id = pcall(LAW._CREATE_LAW_DISPATCH_RESPONSE_FOR_COORDS, me(), pos_of(me()), incident_type, 0, 0, 0, false)
        took("Law incident here", ok and id or tostring(id))
    end)
menu.action(game, "Law Incident at Waypoint (Experimental)", {}, "The same at your map waypoint.", function()
    local wp = util.waypoint()
    if not wp then return say("Set a waypoint first") end
    local z = util.ground_z(wp)
    if z then wp.z = z end
    local ok, id = pcall(LAW._CREATE_LAW_DISPATCH_RESPONSE_FOR_COORDS, me(), wp, incident_type, 0, 0, 0, false)
    took("Law incident at waypoint", ok and id or tostring(id))
end)
menu.action(game, "Law Incident on Me (Experimental)", {}, "A law incident tied to you rather than a place.", function()
    local ok, id = pcall(on_ped, me(), 0, incident_type)
    took("Law incident on me", ok and id or tostring(id))
end)
menu.action(game, "Cancel Incidents", {}, "Deletes the incidents made here.", function()
    for _, id in ipairs(incidents) do call("delete_incident", function() MISC.DELETE_INCIDENT(id) end) end
    say(#incidents .. " incident(s) cancelled")
    incidents = {}
    refresh_incidents()
end)
inc_ref = menu.readonly(game, "Incidents Now", "0")

-- ---- menu: units -------------------------------------------------------------------------------------------------
menu.divider(root, "Units")
count_ref = menu.readonly(root, "Units Now", "0")
menu.action(root, "Send Units Away", {}, "Every unit called here is handed back to the game.", function()
    for _, u in ipairs(units) do release(u) end
    say(#units .. " unit(s) sent away")
    units = {}
    refresh_count()
end)
menu.action(root, "Delete Units", {}, "Removes every unit called here, vehicles and crews.", function()
    for _, u in ipairs(units) do delete_unit(u) end
    say(#units .. " unit(s) deleted")
    units = {}
    refresh_count()
end)

util.on_stop(function()
    for _, u in ipairs(units) do release(u) end
    for _, id in ipairs(incidents) do pcall(MISC.DELETE_INCIDENT, id) end
end)
