-- Bodyguards & Peds (Simple Trainer): random or custom-model bodyguards, random weapons, drivers that follow you or
-- drive you, attackers, hiring peds around you, and animations on your guards. It has the feature set of Simple
-- Trainer's bodyguard and ped menus, written again here (no code from that project). Bodyguards hired here join
-- splitpath-kerosene's own squad (Spawner > Bodyguards), which keeps them with you and fighting.
util.require_natives()
math.randomseed(os.time())

-- A toast that also goes to ViceHook.log, so a test session can be read back afterwards.
local function say(msg)
    util.toast(msg)
    util.log("simple trainer: " .. msg)
end

local root = menu.list(menu.category("Peds"), "Bodyguards & Peds (Simple Trainer)", {}, "Random and custom bodyguards, "
    .. "random weapons, drivers, attackers, hiring peds and animations on your guards.")

local KITS = peds.weapon_kits()
local WEAPONS = {}
for i, k in ipairs(KITS) do WEAPONS[i] = k end
WEAPONS[#KITS + 1] = "Unarmed"
local function kit_index(name)
    for i, k in ipairs(KITS) do if k == name then return i end end
    return 1
end

local model_mode = 1   -- 1 random ped, 2 custom model
local custom_model = nil
local weapon = kit_index("Random Loadout")
local random_weapons = false
local squad = 3
local COP = util.joaat("COP")

local function me() return players.user_ped() end

-- ---- models ------------------------------------------------------------------------------------------------------
local ped_list, car_list
-- Ped list categories that aren't people: shop mannequins and arcade-game characters.
local function not_people(c) return c:sub(1, 10) == "mannequins" or c:sub(1, 6) == "arcade" end
-- A random human from the game's ped list: no animals, mannequins or arcade characters, no police (they can't be
-- guards), not the player models.
local function random_human()
    ped_list = ped_list or util.models("peds")
    for _ = 1, 80 do
        local m = ped_list[math.random(#ped_list)]
        local c = string.lower(m.category or "")
        if m.key ~= 0 and m.state >= 0 and c:sub(1, 7) ~= "animals" and c:sub(1, 6) ~= "police" and c:sub(1, 6) ~= "player"
            and not not_people(c) and (m.state == 1 or util.is_ped_model(m.key)) then
            return m.key, m.name
        end
    end
    return util.model_key("s_m_x_aa_privatesecurityhighend_00"), "s_m_x_aa_privatesecurityhighend_00"
end
local ROAD = {"coupes", "suvs", "muscle", "sports", "super", "off-road"}
local function random_car()
    car_list = car_list or util.models("vehicles")
    local pool = {}
    for _, m in ipairs(car_list) do
        local c = string.lower(m.category or "")
        if m.key ~= 0 and m.state >= 0 then
            for _, r in ipairs(ROAD) do
                if c:sub(1, #r) == r then pool[#pool + 1] = m break end
            end
        end
    end
    for _ = 1, 40 do
        if #pool == 0 then break end
        local m = pool[math.random(#pool)]
        if m.state == 1 or util.is_vehicle_model(m.key) then return m.key, m.name end
    end
end
local function guard_model()
    if model_mode == 2 then
        if not custom_model then return nil end
        return util.model_key(custom_model), custom_model
    end
    return random_human()
end
local function weapon_for()
    if random_weapons then return KITS[math.random(#KITS)] end
    return KITS[weapon]  -- nil: Unarmed
end
local function is_police(p) return PED.GET_PED_RELATIONSHIP_GROUP_HASH(p) == COP end
local function ground(at)
    local z = util.ground_z(at)
    if z and math.abs(z - at.z) < 4 then at.z = z end
    return at
end

-- ---- bodyguards --------------------------------------------------------------------------------------------------
local function hire(p, label)
    local ok, why = peds.hire_bodyguard(p)
    if not ok then return false, why end
    local kit = weapon_for()
    if kit then util.arm_ped(p, kit) end
    return true
end

local function spawn_guards(n)
    if model_mode == 2 and not custom_model then return say("Type a Custom Model first") end
    local made, last_why = 0, nil
    for i = 1, n do
        local key, name = guard_model()
        if not key or key == 0 then return say("No usable ped model") end
        local at = ground(entities.get_offset(me(), (i % 2 == 0 and 1.5 or -1.5), -1.5 - i, 0))
        local p = entities.create_ped(key, at, entities.get_heading(me()))
        if not p then
            last_why = "couldn't create " .. tostring(name)
        elseif not peds.is_human(p) or is_police(p) then
            entities.delete(p)
            last_why = tostring(name) .. " can't be a bodyguard (an animal or police)"
        else
            local ok, why = hire(p, name)
            if ok then made = made + 1 else entities.delete(p) last_why = why end
        end
    end
    if made == 0 then return say("No bodyguard hired: " .. tostring(last_why)) end
    say(made == 1 and "Bodyguard ready" or (made .. " bodyguards ready"))
end

local guards = menu.list(root, "Bodyguards", {}, "Hire random or custom-model guards into your squad.")
menu.list_select(guards, "Bodyguard Model", {}, "Random Ped: any person from the game's ped list, different every time. "
    .. "Custom Model: the model you type below. Never police or animals.", {"Random Ped", "Custom Model"}, 1,
    function(v) model_mode = v end)
menu.text_input(guards, "Custom Model", {}, "A ped model name (or a 0x key) for Custom Model.", function(text)
    text = (text or ""):match("^%s*(.-)%s*$")
    if text == "" then return end
    if util.model_key(text) == 0 then return say("Unknown model: " .. text) end
    custom_model = text
    model_mode = 2
end, "")
menu.list_select(guards, "Weapons", {}, "What each new guard, driver and attacker carries: a built-in loadout, Random "
    .. "Loadout, Gun + Sidearm, a random gun, one random weapon of a category, or nothing.", WEAPONS, weapon,
    function(v) weapon = v end)
menu.toggle(guards, "Random Weapons", {}, "A different random weapon kit for every ped instead of the one above.",
    function(on) random_weapons = on end, false)
menu.slider(guards, "Squad Size", {}, "How many Spawn Squad hires.", 1, 7, 3, 1, function(v) squad = v end)
menu.action(guards, "Spawn Bodyguard", {}, "Hire one guard of the model above.", function() spawn_guards(1) end)
menu.action(guards, "Spawn Squad", {}, "Hire Squad Size guards of the model above.", function() spawn_guards(squad) end)
menu.action(guards, "Hire Nearest Ped", {}, "The person nearest you (within 10 m, not police) joins your bodyguards.", function()
    local m = me()
    local here = entities.get_position(m)
    local best, bestD
    for _, p in ipairs(entities.nearby_peds(10, 32)) do
        if p ~= m and entities.exists(p) and peds.is_human(p) and not ENTITY.IS_ENTITY_DEAD(p) then
            local d = here:distance(entities.get_position(p))
            if not bestD or d < bestD then best, bestD = p, d end
        end
    end
    if not best then return say("Nobody within 10 m") end
    local ok, why = hire(best)
    say(ok and "They work for you now" or ("Can't hire them: " .. tostring(why)))
end)
menu.action(guards, "Random Animation on Guards", {}, "Something different for each of your bodyguards (people animations only).", function()
    local list = peds.bodyguards()
    if #list == 0 then return say("You have no bodyguards") end
    local names = {}
    for _, p in ipairs(list) do names[#names + 1] = tostring(peds.play_random_animation(p)) end
    util.log("simple trainer: animations on " .. #list .. " guard(s): " .. table.concat(names, ", "))
end)
menu.action(guards, "Stop Their Animation", {}, "End what your bodyguards are playing.", function()
    local list = peds.bodyguards()
    for _, p in ipairs(list) do TASK.CLEAR_PED_TASKS(p, true, false) end
    util.log("simple trainer: animation stopped on " .. #list .. " guard(s)")
end)

-- ---- drivers: a ped at the wheel of its own car -------------------------------------------------------------------
-- Follow You: it drives after your vehicle (or after you on foot). Drive You: it waits; get in as a passenger and it
-- drives you to the map waypoint, or cruises when there is none.
local drivers = {}   -- {ped, car, name, dead_at, doing, followed, next_task, wp, speed, style}
local MAX_DRIVERS = 3
local driver_mode = 1
local auto_drive = true
local drive_speed = 60
local STYLE_NAMES = {"Normal", "Rushed", "Avoid Traffic", "Ignore Lights"}
local STYLES = {786603, 1074528293, 786468, 2883621}
local drive_style = 1
local custom_car = nil
local drive_warned = false

local function drop_ride(p, car)
    if p and entities.exists(p) then entities.delete(p) end
    if car and entities.exists(car) and entities.get_user_vehicle_as_handle() ~= car then entities.delete(car) end
end

-- A car `back` metres behind you (or beside you on foot) with a ped of `ped_key` at the wheel.
local function make_ride(ped_key, car_key, back)
    local m = me()
    local mine = entities.get_user_vehicle_as_handle()
    local around = mine or m
    local at
    if mine or back > 0 then at = entities.get_offset(around, 0, -math.max(back, 9), 0)
    else at = entities.get_offset(around, 4, 2, 0) end
    local car = entities.create_vehicle(car_key, ground(at), entities.get_heading(around))
    if not car then return nil, nil, "the car could not be created" end
    local p = entities.create_ped(ped_key, entities.get_offset(car, -2.5, 0, 0), entities.get_heading(car))
    if not p then drop_ride(nil, car) return nil, nil, "the ped could not be created" end
    if not peds.is_human(p) or is_police(p) then
        drop_ride(p, car)
        return nil, nil, "that model can't drive for you (an animal or police)"
    end
    if not peds.put_in_vehicle(p, car, -1) then
        drop_ride(p, car)
        return nil, nil, "the ped could not be seated at the wheel"
    end
    return p, car
end

local function car_model()
    if custom_car then return util.model_key(custom_car), custom_car end
    return random_car()
end

local function spawn_driver()
    if #drivers >= MAX_DRIVERS then return say("You already have " .. MAX_DRIVERS .. " drivers") end
    local ck, cname = car_model()
    local pk, pname = guard_model()
    if not ck or ck == 0 then return say("No car model to use") end
    if not pk or pk == 0 then return say("No usable ped model (Custom Model?)") end
    local p, car, why = make_ride(pk, ck, 0)
    if not p then
        util.log("simple trainer: driver " .. tostring(pname) .. " in " .. tostring(cname) .. ": " .. why)
        return say("Couldn't spawn the driver: " .. why)
    end
    peds.ally(p)
    local kit = weapon_for()
    if kit then util.arm_ped(p, kit) end
    local d = {ped = p, car = car, name = tostring(pname) .. " (" .. tostring(cname) .. ")", doing = 0, next_task = 0, next_ally = 0}
    drivers[#drivers + 1] = d
    util.log("simple trainer: driver " .. d.name .. " ready")
    say(driver_mode == 1 and (d.name .. " will follow you") or (d.name .. " is waiting: get in as a passenger"))
end

local function dismiss_drivers()
    for _, d in ipairs(drivers) do drop_ride(d.ped, d.car) end
    drivers = {}
end

local function unsupported()
    if drive_warned then return end
    drive_warned = true
    say("This game build has no driving task for that: the driver stays put")
end

local function drive_tick(now)
    local m = me()
    local mine = entities.get_user_vehicle_as_handle()
    local speed = drive_speed / 3.6
    local style = STYLES[drive_style] or STYLES[1]
    local kept = {}
    for _, d in ipairs(drivers) do
        if entities.exists(d.ped) and not d.dead_at and ENTITY.IS_ENTITY_DEAD(d.ped) then
            d.dead_at = now
            say("Your driver is down")
        end
        if not entities.exists(d.ped) or (d.dead_at and now - d.dead_at > 10000) then
            drop_ride(d.ped, d.car)
        else
            kept[#kept + 1] = d
        end
    end
    drivers = kept
    for _, d in ipairs(drivers) do
        if not d.dead_at and entities.exists(d.car) and peds.vehicle_of(d.ped) == d.car then
            if now >= d.next_ally then d.next_ally = now + 2000 peds.ally(d.ped) end
            if d.speed ~= speed or d.style ~= style then d.speed, d.style, d.doing = speed, style, 0 end
            local inside = mine == d.car
            if inside or driver_mode == 2 then
                if not inside then  -- Drive You: wait for you
                    if d.doing ~= 0 then peds.clear_tasks(d.ped, false) end
                    d.doing = 0
                else
                    local wp = auto_drive and util.waypoint() or nil
                    if wp then
                        local moved = d.doing < 2 or d.doing == 4 or not d.wp or wp:distance2d(d.wp) > 5
                        if moved then
                            d.wp = wp
                            if peds.drive_to(d.ped, d.car, wp, speed, style) then
                                d.doing = 2
                                util.log(string.format("simple trainer: %s drives you to the waypoint (%.0f m away)", d.name,
                                    entities.get_position(d.car):distance2d(wp)))
                            else unsupported() end
                        elseif d.doing == 2 and entities.get_position(d.car):distance2d(wp) < 15 then
                            peds.clear_tasks(d.ped, false)
                            d.doing = 3
                            say("Arrived")
                        end
                    elseif d.doing ~= 1 then
                        if peds.drive_wander(d.ped, d.car, speed, style) then
                            d.doing = 1
                            util.log("simple trainer: " .. d.name .. " cruises (no waypoint)")
                        else unsupported() end
                    end
                end
            else
                -- Follow You: after your vehicle, or after you on foot. Refreshed now and then in case the game dropped it.
                local target = mine or m
                if d.doing ~= 4 or target ~= d.followed or now >= d.next_task then
                    if peds.drive_after(d.ped, d.car, target, speed, style) then
                        if d.doing ~= 4 or target ~= d.followed then
                            util.log("simple trainer: " .. d.name .. " follows your " .. (mine and "vehicle" or "position"))
                        end
                        d.doing, d.followed, d.next_task = 4, target, now + 15000
                    else
                        unsupported()
                    end
                end
            end
        end
    end
end

local drv = menu.list(root, "Drivers", {}, "A driver in its own car that follows you, or drives you around.")
menu.list_select(drv, "Driver Mode", {}, "Follow You: it drives after you. Drive You: it waits; get in as a passenger and it "
    .. "drives you to the waypoint (Auto-Drive) or cruises.", {"Follow You", "Drive You"}, 1, function(v) driver_mode = v end)
menu.toggle(drv, "Auto-Drive to Waypoint", {}, "Drive You: to the map waypoint when there is one, else cruise.",
    function(on) auto_drive = on end, true)
menu.slider(drv, "Speed", {}, "Driving speed in km/h.", 20, 200, 60, 10, function(v) drive_speed = v end)
menu.list_select(drv, "Driving Style", {}, "How the driver behaves in traffic.", STYLE_NAMES, 1, function(v) drive_style = v end)
menu.text_input(drv, "Car Model", {}, "A vehicle model name for drivers and attacking drivers. Empty: a random road car.",
    function(text)
        text = (text or ""):match("^%s*(.-)%s*$")
        if text == "" then custom_car = nil return say("Drivers get a random road car") end
        if util.model_key(text) == 0 then return say("Unknown model: " .. text) end
        custom_car = text
    end, "")
menu.action(drv, "Spawn Driver", {}, "A driver (Bodyguard Model, Weapons) in its own car behind you. Up to 3.", spawn_driver)
menu.action(drv, "Dismiss Drivers", {}, "Remove your drivers and their cars (not one you're sitting in).", function()
    if #drivers == 0 then return say("You have no drivers") end
    dismiss_drivers()
    say("Drivers dismissed")
end)

-- ---- attackers: armed peds (on foot or driving) that come for you ------------------------------------------------
local attackers = {}  -- {ped, car, dead_at, next_task}
local MAX_ATTACKERS = 12
local attack_dist = 6

local function arm_attacker(p)
    PED.SET_PED_KEEP_TASK(p, true)
    peds.ignore_events(p)
    peds.combat_style(p, {
        ability = 2, movement = 2, range = 1, target_loss = 1,
        on = {"AlwaysFight", "CanChaseTargetOnFoot", "CanFightArmedPedsWhenNotArmed", "DisableFleeFromCombat", "UseVehicle", "DoDrivebys"},
        off = {"AlwaysFlee", "CanBeOverwhelmed", "FleeWhilstInVehicle", "FleeIfVehicleDamaged"},
    })
    util.arm_ped(p, weapon_for() or "Random Gun")  -- an attacker is never unarmed
    peds.fight(p, me())
end

local function spawn_attacker(driving)
    if #attackers >= MAX_ATTACKERS then return say("That's " .. MAX_ATTACKERS .. " attackers: Remove Attackers first") end
    local pk, pname = random_human()
    local a = {next_task = util.current_time_millis() + 3000}
    if driving then
        local ck = car_model()
        if not ck or ck == 0 then return say("No car model to use") end
        local p, car, why = make_ride(pk, ck, attack_dist + 6)
        if not p then return say("Couldn't spawn the attacker: " .. why) end
        a.ped, a.car = p, car
    else
        local p = entities.create_ped(pk, ground(entities.get_offset(me(), 0, -attack_dist, 0)), entities.get_heading(me()))
        if not p then return say("Couldn't spawn the attacker") end
        if not peds.is_human(p) then
            entities.delete(p)
            return say("Couldn't spawn the attacker: " .. tostring(pname) .. " is not a person")
        end
        a.ped = p
    end
    arm_attacker(a.ped)
    attackers[#attackers + 1] = a
    util.log(string.format("simple trainer: attacker %s%s, %d m behind you", tostring(pname), driving and " in a car" or "", attack_dist))
    say(driving and "An attacker is driving at you" or "An attacker is behind you")
end

local function remove_attackers()
    for _, a in ipairs(attackers) do drop_ride(a.ped, a.car) end
    attackers = {}
end

local function attack_tick(now)
    local m = me()
    local kept = {}
    for _, a in ipairs(attackers) do
        if entities.exists(a.ped) and not a.dead_at and ENTITY.IS_ENTITY_DEAD(a.ped) then a.dead_at = now end
        if not entities.exists(a.ped) or (a.dead_at and now - a.dead_at > 20000) then
            drop_ride(a.ped, a.car)
        else
            kept[#kept + 1] = a
            if not a.dead_at and now >= a.next_task then
                a.next_task = now + 3000
                if not peds.in_combat_with(a.ped, m) then peds.fight(a.ped, m) end
            end
        end
    end
    attackers = kept
end

local atk = menu.list(root, "Attackers", {}, "Armed peds that come for you, on foot or driving.")
menu.slider(atk, "Distance", {}, "How far behind you they spawn (metres).", 3, 40, 6, 1, function(v) attack_dist = v end)
menu.action(atk, "Spawn Attacker", {}, "An armed person behind you (Weapons on the Bodyguards page; never unarmed).",
    function() spawn_attacker(false) end)
menu.action(atk, "Spawn Attacking Driver", {}, "An armed person in a car (Car Model on the Drivers page) that comes for you.",
    function() spawn_attacker(true) end)
menu.action(atk, "Remove Attackers", {}, "Remove every attacker and their cars.", function()
    if #attackers == 0 then return say("No attackers") end
    remove_attackers()
    say("Attackers removed")
end)

-- ---- every frame -------------------------------------------------------------------------------------------------
util.create_tick_handler(function()
    local now = util.current_time_millis()
    if #drivers > 0 then drive_tick(now) end
    if #attackers > 0 then attack_tick(now) end
    return true
end)

util.on_stop(function()
    dismiss_drivers()
    remove_attackers()
end)
