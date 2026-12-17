-- Police Traffic: more patrol cars among ordinary traffic. It raises the traffic the game creates (and turns random
-- police on when it starts), so the game's own patrol spawning has more to work with. No vehicles of its own.
util.require_natives()

local page = menu.list(menu.category("World"), "Police Traffic", {}, "More patrol cars in ordinary traffic.")

local levels = {1.5, 2.0, 3.0}
local names = {"x1.5", "x2", "x3"}
local level = 1
local started = false

menu.persist(menu.list_select(page, "Presence", {}, "How far the traffic is raised while it's on. Most traffic the game "
    .. "already had stays; lower World > Traffic Density instead if you also want the existing cars thinned.",
    names, 1, function(v) level = v end))

menu.persist(menu.toggle_loop(page, "Police Traffic", {}, "More patrol cars in ordinary traffic. The police share of "
    .. "traffic is the game's own data, which a script can't change: this raises the traffic that share is applied to.",
    function()
        if not started then
            -- A switch, not a per-frame value: set once, so it doesn't fight World > No Random Police or a story
            -- script that turns random police off on purpose.
            started = true
            PED.SET_CREATE_RANDOM_COPS(true)
            util.log("police traffic: " .. (names[level] or "x1.5"))
        end
        local m = levels[level] or 1.5
        VEHICLE.SET_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(m)
        VEHICLE.SET_RANDOM_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(m)
        VEHICLE.SET_PARKED_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(m)
    end,
    function()
        -- The multipliers are per-frame values the game drops by itself once they stop being set.
        started = false
        util.log("police traffic: off")
    end))
