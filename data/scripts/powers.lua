-- Powers: a custom maximum health, an on-screen health readout and "the Force" (lift, slam or push the cars and
-- people around you with the number pad). God Mode, Force Field and Fast Health Regeneration are on the native
-- Player page.
util.require_natives()

local root = menu.list(menu.category("Player"), "Powers", {},
    "Custom max health, a health readout and the Force (Num 9 lift, Num 6 slam, Num 8 push).")

local function say(msg)
    util.toast(msg)
    util.log("powers: " .. msg)
end

local warned = {}
local function call(tag, fn, ...)
    local ok, err = pcall(fn, ...)
    if not ok and not warned[tag] then
        warned[tag] = true
        util.log("powers: " .. tag .. ": " .. tostring(err))
    end
    return ok
end

local function me() return players.user_ped() end

-- The entity's maximum (what the game's own health bar uses). GTA VI works it out again from the character's strength,
-- so Custom Max Health puts it back whenever the game changes it.
local function max_health(p)
    local ok, v = pcall(function() return ENTITY.GET_ENTITY_MAX_HEALTH(p, false) end)
    return ok and v or nil
end
local function set_max_health(p, v)
    call("set_max", function() ENTITY.SET_ENTITY_MAX_HEALTH(p, v) end)
end

-- ============================================================ Health
local health = menu.list(root, "Health", {}, "A higher (or lower) maximum health, kept while it's on.")
local default_max = nil   -- what the game gave you, put back when Custom Max Health goes off
local wanted_max = 1000
local applied = nil       -- the value last announced, so the toast comes once per change
local filled = nil

menu.slider(health, "Max Health", {}, "The maximum Custom Max Health keeps you at.", 100, 9000, 1000, 50,
    function(v) wanted_max = v end)

menu.toggle_loop(health, "Custom Max Health", {}, "Keeps your maximum health at the slider's value and fills it "
    .. "when it changes. Off: back to the game's own maximum.",
    function()
        local p = me()
        if not p then return end
        local cur = max_health(p)
        if not cur then return end
        if not default_max then
            default_max = cur
            util.log("powers: the game's max health is " .. cur)
        end
        if cur ~= wanted_max then set_max_health(p, wanted_max) end
        if filled ~= wanted_max then
            entities.set_health(p, wanted_max)
            filled = wanted_max
        end
        if applied ~= wanted_max then
            applied = wanted_max
            say("Max health " .. wanted_max)
        end
    end, function()
        local p = me()
        if p and default_max then
            set_max_health(p, default_max)
            local h = entities.get_health(p) or 0
            if h > default_max then entities.set_health(p, default_max) end
            say("Max health back to " .. default_max)
        end
        default_max, applied, filled = nil, nil, nil
    end)

menu.action(health, "Fill Health", {}, "Back to full health at once.", function()
    local p = me()
    local m = p and max_health(p)
    if m then entities.set_health(p, m) end
end)

menu.toggle_loop(health, "Health Readout", {}, "Shows your health and maximum at the top left.", function()
    local p = me()
    if not p then return end
    local h = entities.get_health(p) or 0
    local m = max_health(p) or 0
    directx.draw_rect(0.012, 0.012, 0.11, 0.032, {r = 0, g = 0, b = 0, a = 0.45})
    directx.draw_text(0.018, 0.017, "Health " .. h .. " / " .. m, 0, 0.9, {r = 1, g = 1, b = 1, a = 1})
end)

-- ============================================================ The Force
local force = menu.list(root, "The Force", {}, "Hold Num 9 to lift, Num 6 to slam down, Num 8 to push away the "
    .. "cars (and people, if on) around you.")
local radius, strength, with_peds = 30, 100, false

menu.slider(force, "Reach", {}, "Metres around you.", 5, 100, 30, 5, function(v) radius = v end)
menu.slider(force, "Strength", {}, "Percent: 100 is a gentle lift, 300 throws them.", 25, 300, 100, 25,
    function(v) strength = v end)
menu.toggle(force, "People Too", {}, "Also moves the people around you, not only cars.", function(on) with_peds = on end,
    false)

local function targets()
    local list = {}
    local mine = entities.get_user_vehicle_as_handle()
    for _, v in ipairs(entities.nearby_vehicles(radius, 48)) do
        if v ~= mine and entities.exists(v) then list[#list + 1] = v end
    end
    if with_peds then
        local p0 = me()
        for _, p in ipairs(entities.nearby_peds(radius, 48)) do
            if p ~= p0 and entities.exists(p) and not (mine and peds.vehicle_of(p) == mine) then list[#list + 1] = p end
        end
    end
    return list
end

menu.toggle_loop(force, "The Force", {}, "On: Num 9 lifts, Num 6 slams down, Num 8 pushes away.", function()
    local lift, slam, push = util.is_key_down("NUM9"), util.is_key_down("NUM6"), util.is_key_down("NUM8")
    if not (lift or slam or push) then return end
    local s = strength / 100.0
    local centre = entities.get_position(me())
    for _, e in ipairs(targets()) do
        local vel = entities.get_velocity(e) or v3(0.0, 0.0, 0.0)
        if lift then
            entities.set_velocity(e, v3(vel.x * 0.9, vel.y * 0.9, 6.0 * s))
        elseif slam then
            entities.set_velocity(e, v3(vel.x, vel.y, -40.0 * s))
        elseif push and centre then
            local p = entities.get_position(e)
            if p then
                local d = v3(p.x - centre.x, p.y - centre.y, 0.0)
                local len = math.max(0.5, math.sqrt(d.x * d.x + d.y * d.y))
                entities.set_velocity(e, v3(d.x / len * 20.0 * s, d.y / len * 20.0 * s, 3.0 * s))
            end
        end
    end
end)
