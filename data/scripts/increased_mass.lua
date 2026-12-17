-- Increased Mass, the ramming mode as MenyooSP does it (set_vehicle_heavy_mass_tick; written again for this game's
-- natives, none of Menyoo's code): every frame you're moving, your vehicle is made unbreakable, repaired when damaged,
-- glued down (friction 100) and the driver belted in; every vehicle it touches gets a push of your speed x 3.5 away from
-- you, and your speed is put back so you plough on. The push goes along the line from your car to the other (there's
-- no collision-normal native), and the seatbelt is ped flag 6.
util.require_natives()

local page = menu.list(menu.category("Vehicles"), "Increased Mass", {}, "A ramming mode for the vehicle you drive.")

local strengths = {0.5, 1.0, 2.0, 4.0}
local strength = 2
local PUSH, MIN_SPEED, SCAN, FRICTION = 3.5, 0.5, 15.0, 100.0
local SEATBELT_FLAG = 6

local own, own_driver = nil, nil
local pushes, top_speed, next_log = 0, 0.0, 0
local logged_on = false

local function release()
    if own and entities.exists(own) then
        VEHICLE.SET_VEHICLE_CAN_BREAK(own, true)
        VEHICLE.SET_VEHICLE_CAN_BE_VISIBLY_DAMAGED(own, true)
        VEHICLE.SET_VEHICLE_TYRES_CAN_BURST(own, true)
        ENTITY.SET_ENTITY_CAN_BE_DAMAGED(own, true)
        ENTITY.SET_ENTITY_INVINCIBLE(own, false)  -- Indestructible puts its own back within half a second
        VEHICLE.SET_VEHICLE_FRICTION_OVERRIDE(own, 1.0)
    end
    if own_driver and entities.exists(own_driver) then
        PED.SET_PED_CONFIG_FLAG(own_driver, SEATBELT_FLAG, false)
        PED.SET_PED_CAN_BE_KNOCKED_OFF_VEHICLE(own_driver, 0)
    end
    own, own_driver = nil, nil
end

local function hold(v, driver)
    VEHICLE.SET_VEHICLE_CAN_BREAK(v, false)
    VEHICLE.SET_VEHICLE_CAN_BE_VISIBLY_DAMAGED(v, false)
    VEHICLE.SET_VEHICLE_TYRES_CAN_BURST(v, false)
    ENTITY.SET_ENTITY_CAN_BE_DAMAGED(v, false)
    ENTITY.SET_ENTITY_INVINCIBLE(v, true)
    if VEHICLE.GET_VEHICLE_BODY_HEALTH(v) < 1000.0 or VEHICLE.GET_VEHICLE_ENGINE_HEALTH(v) < 1000.0 then
        VEHICLE.SET_VEHICLE_FIXED(v)
        VEHICLE.SET_VEHICLE_ENGINE_HEALTH(v, 1000.0)
        VEHICLE.SET_VEHICLE_BODY_HEALTH(v, 1000.0)
        VEHICLE.SET_VEHICLE_PETROL_TANK_HEALTH(v, 1000.0)
        VEHICLE.SET_VEHICLE_UNDRIVEABLE(v, false)
    end
    VEHICLE.SET_VEHICLE_FRICTION_OVERRIDE(v, FRICTION)
    if driver then
        PED.SET_PED_CONFIG_FLAG(driver, SEATBELT_FLAG, true)
        PED.SET_PED_CAN_BE_KNOCKED_OFF_VEHICLE(driver, 1)
    end
end

local function tick()
    local v = entities.get_user_vehicle_as_handle()
    if not v or not entities.exists(v) then
        release()
        return
    end
    local driver = VEHICLE.GET_PED_IN_VEHICLE_SEAT(v, -1)
    if driver and not entities.exists(driver) then driver = nil end
    if v ~= own or driver ~= own_driver then
        release()
        own, own_driver = v, driver
    end
    local speed = ENTITY.GET_ENTITY_SPEED(v)
    if speed < MIN_SPEED then return end
    hold(v, driver)

    local mine = entities.get_position(v)
    local fwd = ENTITY.GET_ENTITY_FORWARD_VECTOR(v)
    local vel = entities.get_velocity(v)
    local sign = (vel.x * fwd.x + vel.y * fwd.y) < 0 and -1.0 or 1.0
    local f = speed * PUSH * (strengths[strength] or 1.0)
    local touched = false
    for _, other in ipairs(entities.nearby_vehicles(SCAN, 48)) do
        if other ~= v and entities.exists(other) and ENTITY.IS_ENTITY_TOUCHING_ENTITY(v, other) then
            local at = entities.get_position(other)
            local dx, dy = at.x - mine.x, at.y - mine.y
            local len = math.sqrt(dx * dx + dy * dy)
            if len >= 0.05 then
                dx, dy = dx / len, dy / len
                ENTITY.APPLY_FORCE_TO_ENTITY(other, 1, v3(dx * f, dy * f, 0.0), v3(0.0, 0.0, 0.0), 0, false, true, true, false, true)
                touched = true
                pushes = pushes + 1
            end
        end
    end
    if touched then
        VEHICLE.SET_VEHICLE_FORWARD_SPEED(v, sign * speed, false)  -- the hit doesn't slow you
        if speed > top_speed then top_speed = speed end
    end
    local now = util.current_time_millis()
    if pushes > 0 and now >= next_log then
        util.log(string.format("mass: %d push(es), up to %.1f m/s, x%.1f", pushes, top_speed, strengths[strength] or 1.0))
        pushes, top_speed, next_log = 0, 0.0, now + 1000
    end
end

menu.persist(menu.toggle_loop(page, "Increased Mass", {}, "While you're moving, your vehicle can't break, is repaired "
    .. "when damaged, is glued to the road and the driver is belted in; every vehicle it touches is shoved away with your "
    .. "speed x 3.5, and you keep your speed. Off: everything goes back.",
    function()
        if not logged_on then
            logged_on = true
            util.log("mass: on")
        end
        tick()
    end,
    function()
        release()
        logged_on = false
        util.log("mass: off")
    end))

menu.persist(menu.list_select(page, "Mass Strength", {}, "How hard Increased Mass shoves what you hit. Menyoo (x1) is "
    .. "the original's force.", {"Light (x0.5)", "Menyoo (x1)", "Strong (x2)", "Extreme (x4)"}, 2,
    function(v) strength = v end))

util.on_stop(release)
