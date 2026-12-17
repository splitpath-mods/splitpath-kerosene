-- Duel: pairs of armed NPCs that fight each other. Each press of Spawn Duel adds one or more pairs (Fighter A vs
-- Fighter B); every pair stays until Clear All Duels. Team mode: all A fighters against all B fighters. Free-for-all:
-- everyone against everyone. Weapons go through splitpath-kerosene's NPC weapon kits (the game's inventory give).
util.require_natives()
math.randomseed(os.time())

local root = menu.list(menu.category("Peds"), "Duel", {}, "Pairs of armed NPCs that fight each other.")

-- ---- settings ----------------------------------------------------------------------------------------------------
local KITS = peds.weapon_kits()
local WEAPON_NAMES = {}
for i, k in ipairs(KITS) do WEAPON_NAMES[i] = k end
local UNARMED = #KITS + 1
local EXACT = #KITS + 2
WEAPON_NAMES[UNARMED] = "Unarmed"
WEAPON_NAMES[EXACT] = "Exact Weapon"

local HEALTH = {200, 400, 800}
local SIDE_NAME = {"Fighter A", "Fighter B"}
local function find_kit(name)
    for i, k in ipairs(KITS) do if k == name then return i end end
    return 1
end
local side = {
    {model = 1, custom = nil, weapon = find_kit("Close Quarters"), exact = nil, exact_name = nil, health = 1, accuracy = 60, skill = 3, style = 3},
    {model = 1, custom = nil, weapon = find_kit("Marksman"), exact = nil, exact_name = nil, health = 1, accuracy = 60, skill = 3, style = 3},
}
local mode = 1           -- 1 team, 2 free-for-all
local pairs_per_spawn = 1
local distance = 4
local attack_you = false
local clear_fallen = false

local MAX_PAIRS, TRIES, FALLEN_FOR = 16, 3, 30000
local FALLBACK = {"s_m_x_aa_privatesecurityhighend_00", "s_m_x_aa_elitecoastguardheavy_00"}

-- ---- state -------------------------------------------------------------------------------------------------------
local duels = {}       -- {a, b, a_down, b_down, reported}
local pending = 0
local generation = 0   -- bumped by Clear: a spawn that started before it throws its fighters away

local function weapon_label(s)
    if s.weapon <= #KITS then return KITS[s.weapon] end
    if s.weapon == EXACT and s.exact then return s.exact_name or string.format("0x%08X", s.exact) end
    return "Unarmed"
end

local function standing(p) return p ~= nil and entities.exists(p) and not ENTITY.IS_ENTITY_DEAD(p) end

local function remove_fighter(p)
    if p and entities.exists(p) and not entities.delete(p) and entities.exists(p) then
        entities.set_no_longer_needed(p)  -- couldn't delete it (in a vehicle, or a scene has it): back to the game
    end
end

-- A random human ped from the game's list: no animals, mannequins or arcade characters, not the player models,
-- none of `avoid`.
local ped_list
local function random_model(avoid)
    ped_list = ped_list or util.models("peds")
    local pool = {}
    for _, m in ipairs(ped_list) do
        local c = string.lower(m.category or "")
        if m.key ~= 0 and m.state >= 0 and not avoid[m.key] and c:sub(1, 7) ~= "animals" and c:sub(1, 6) ~= "player"
            and c:sub(1, 10) ~= "mannequins" and c:sub(1, 6) ~= "arcade" then
            pool[#pool + 1] = m
        end
    end
    while #pool > 0 do
        local i = math.random(#pool)
        local m = pool[i]
        pool[i] = pool[#pool]
        pool[#pool] = nil
        if m.state == 1 or util.is_ped_model(m.key) then return m.key, m.name end
    end
    for _, f in ipairs(FALLBACK) do
        local key = util.model_key(f)
        if key ~= 0 and not avoid[key] then return key, f end
    end
end

local function model_for(s, avoid)
    if s.model == 2 and s.custom then
        local key = util.model_key(s.custom)
        if avoid[key] then return nil end
        return key, s.custom
    end
    return random_model(avoid)
end

local GROUP_A, GROUP_B = util.joaat("KEROSENE_DUEL_A"), util.joaat("KEROSENE_DUEL_B")

-- Who hates whom: rivals always; in free-for-all a side hates itself too. You: left alone, or hated both ways.
local function set_relations()
    PED.SET_RELATIONSHIP_BETWEEN_GROUPS(5, GROUP_A, GROUP_B)
    PED.SET_RELATIONSHIP_BETWEEN_GROUPS(5, GROUP_B, GROUP_A)
    PED.SET_RELATIONSHIP_BETWEEN_GROUPS(mode == 2 and 5 or 1, GROUP_A, GROUP_A)
    PED.SET_RELATIONSHIP_BETWEEN_GROUPS(mode == 2 and 5 or 1, GROUP_B, GROUP_B)
    local mine = PED.GET_PED_RELATIONSHIP_GROUP_HASH(players.user_ped())
    if not mine or mine == 0 then return end
    local rel = attack_you and 5 or 3
    for _, g in ipairs({GROUP_A, GROUP_B}) do
        PED.SET_RELATIONSHIP_BETWEEN_GROUPS(rel, mine, g)
        PED.SET_RELATIONSHIP_BETWEEN_GROUPS(rel, g, mine)
    end
end

-- Combat settings and health for one fighter.
local function prepare(p, s)
    peds.combat_style(p, {
        ability = s.skill - 1,
        movement = ({0, 1, 2})[s.style] or 2,  -- Stationary, Defensive, Will Advance
        range = 2,                             -- Far
        target_loss = 1,                       -- Never lose the target
        on = {"AlwaysFight", "CanChaseTargetOnFoot", "CanFightArmedPedsWhenNotArmed", "DisableFleeFromCombat", "DisablePinnedDown"},
        off = {"AlwaysFlee", "CanBeOverwhelmed"},
    })
    PED.SET_PED_ACCURACY(p, s.accuracy)
    local hp = HEALTH[s.health] or 200
    ENTITY.SET_ENTITY_MAX_HEALTH(p, hp)
    ENTITY.SET_ENTITY_HEALTH(p, hp, nil, false, false)
    PED.SET_PED_KEEP_TASK(p, true)
end

local function arm(p, s)
    if s.weapon <= #KITS then util.arm_ped(p, KITS[s.weapon])
    elseif s.weapon == EXACT and s.exact then util.arm_ped(p, s.exact) end
end

-- Keeps p on a living enemy: its partner first (team mode), else the nearest standing fighter it may fight; you, when
-- They Attack You Too is on and nobody else is left.
local function keep_fighting(p, partner, is_a)
    local foe = (mode == 1 and standing(partner)) and partner or nil
    if not foe then
        local at = entities.get_position(p)
        local best = 1e9
        for _, o in ipairs(duels) do
            for k, cand in ipairs({o.a, o.b}) do
                if cand ~= p and standing(cand) and not (mode == 1 and (k == 2) ~= is_a) then
                    local d = at:distance(entities.get_position(cand))
                    if d < best then best, foe = d, cand end
                end
            end
        end
    end
    if not foe and attack_you then foe = players.user_ped() end
    if not foe or peds.in_combat_with(p, foe) then return end  -- re-tasking restarts the fight
    TASK.TASK_COMBAT_PED(p, foe, 0, 0, 0, 0)
end

-- One pair. False: nothing made (the reason is logged).
local function spawn_pair(index, gen)
    local me = players.user_ped()
    local made, names, avoid = {}, {}, {}
    for i = 1, 2 do
        for _ = 1, TRIES do
            if gen ~= generation or made[i] then break end
            local key, name = model_for(side[i], avoid)
            if not key then break end
            if side[i].model == 1 then avoid[key] = true end  -- tried: not again, and not the other fighter's model
            -- Pairs line up ahead of you, 2.5 m apart.
            local at = entities.get_offset(me, (i == 2 and distance or -distance) * 0.5, 3.0 + 2.5 * index, 0.0)
            local z = util.ground_z(at)
            if z and math.abs(z - at.z) < 4 then at.z = z end
            local p = entities.create_ped(key, at, entities.get_heading(me))
            if not p then
                util.log("duel: could not create " .. tostring(name))
            elseif not peds.is_human(p) then
                util.log("duel: " .. tostring(name) .. " is not a human ped, trying another")
                remove_fighter(p)
            else
                ENTITY.SET_ENTITY_AS_MISSION_ENTITY(p, true, true)  -- stays until Clear All Duels
                PED.SET_PED_RELATIONSHIP_GROUP_HASH(p, i == 1 and GROUP_A or GROUP_B)
                made[i], names[i] = p, name
            end
        end
    end
    if gen ~= generation or not made[1] or not made[2] then
        remove_fighter(made[1])
        remove_fighter(made[2])
        return false
    end
    for i = 1, 2 do
        prepare(made[i], side[i])
        arm(made[i], side[i])
    end
    if gen ~= generation then
        remove_fighter(made[1])
        remove_fighter(made[2])
        return false
    end
    TASK.TASK_COMBAT_PED(made[1], made[2], 0, 0, 0, 0)
    TASK.TASK_COMBAT_PED(made[2], made[1], 0, 0, 0, 0)
    duels[#duels + 1] = {a = made[1], b = made[2], next_task = util.current_time_millis() + 2000}
    util.log(string.format("duel %d: %s (%s) vs %s (%s)", #duels, names[1], weapon_label(side[1]), names[2], weapon_label(side[2])))
    return true
end

local function spawn()
    local room = MAX_PAIRS - #duels - pending
    if room <= 0 then return util.toast("That's " .. MAX_PAIRS .. " duels: Clear All Duels first") end
    for i = 1, 2 do
        if side[i].model == 2 and not side[i].custom then return util.toast(SIDE_NAME[i] .. ": pick a Custom Model first") end
    end
    local n = math.min(pairs_per_spawn, room)
    local gen = generation
    pending = pending + n
    set_relations()
    local made = 0
    for i = 0, n - 1 do
        pending = pending - 1
        if gen == generation and #duels < MAX_PAIRS and spawn_pair(i, gen) then made = made + 1 end
    end
    if gen ~= generation then return end
    if made == 0 then return util.toast("Couldn't spawn the duel (see the log)") end
    local a, b = weapon_label(side[1]), weapon_label(side[2])
    util.toast(made == 1 and ("Duel: " .. a .. " vs " .. b) or (made .. " duels: " .. a .. " vs " .. b))
end

local function clear()
    generation = generation + 1
    for _, d in ipairs(duels) do
        remove_fighter(d.a)
        remove_fighter(d.b)
    end
    duels = {}
end

-- ---- pages -------------------------------------------------------------------------------------------------------
local weapon_rows = {}
for i = 1, 2 do
    local s = side[i]
    local page = menu.list(root, SIDE_NAME[i], {}, SIDE_NAME[i] .. "'s model, weapons, health, accuracy, skill and style.")
    menu.list_select(page, "Model", {}, "Random Ped: a different person from the game's ped list every time (no animals). "
        .. "Custom Model: the model you name below.", {"Random Ped", "Custom Model"}, 1, function(v) s.model = v end)
    menu.text_input(page, "Custom Model", {}, "A ped model name (or a 0x key) for Custom Model.", function(text)
        text = (text or ""):match("^%s*(.-)%s*$")
        if text == "" then return end
        if util.model_key(text) == 0 then return util.toast("Unknown model: " .. text) end
        s.custom = text
        s.model = 2
    end, "")
    weapon_rows[i] = menu.list_select(page, "Weapons", {}, "A built-in loadout (several weapons), Random Loadout, Gun + "
        .. "Sidearm (a long gun, a pistol and a melee weapon), Random Gun, one random weapon of a category, Unarmed, or the "
        .. "Exact Weapon you pick below.", WEAPON_NAMES, s.weapon, function(v) s.weapon = v end)
    local pick = menu.list(page, "Pick Exact Weapon", {}, "Choose one weapon by category and name; Weapons switches to Exact Weapon.")
    for _, cat in ipairs(peds.weapon_categories()) do
        local catPage = menu.list(pick, cat, {}, "")
        for _, w in ipairs(peds.weapons_in(cat)) do
            menu.action(catPage, w.name, {}, string.format("Give %s this weapon. 0x%08X.", SIDE_NAME[i], w.hash), function()
                s.exact, s.exact_name = w.hash, w.name
                s.weapon = EXACT
                menu.set_value(weapon_rows[i], EXACT)
                util.toast(SIDE_NAME[i] .. ": " .. w.name)
            end)
        end
    end
    menu.list_select(page, "Health", {}, "How much punishment this fighter takes.", {"Normal", "Tough (2x)", "Tank (4x)"}, 1,
        function(v) s.health = v end)
    menu.slider(page, "Accuracy", {}, "How often its shots hit (percent).", 0, 100, 60, 5, function(v) s.accuracy = v end)
    menu.list_select(page, "Skill", {}, "The game's combat ability: how well it uses cover, aims and moves under fire.",
        {"Poor", "Average", "Professional"}, 3, function(v) s.skill = v end)
    menu.list_select(page, "Style", {}, "Hold Ground: shoots from where it stands. Defensive: keeps its distance. Advance: closes in.",
        {"Hold Ground", "Defensive", "Advance"}, 3, function(v) s.style = v end)
    menu.action(page, "Copy to the Other Fighter", {}, "Give the other fighter these same settings.", function()
        local o = side[3 - i]
        for k, v in pairs(s) do o[k] = v end
        menu.set_value(weapon_rows[3 - i], o.weapon)
        util.toast(SIDE_NAME[3 - i] .. " now matches " .. SIDE_NAME[i] .. " (its other rows show their old values)")
    end)
end

menu.list_select(root, "Mode", {}, "Team: every Fighter A against every Fighter B. Free-for-all: everyone against everyone.",
    {"Team A vs Team B", "Free-for-all"}, 1, function(v) mode = v end)
menu.slider(root, "Pairs per Spawn", {}, "How many pairs one press of Spawn Duel adds.", 1, 5, 1, 1, function(v) pairs_per_spawn = v end)
menu.slider(root, "Distance", {}, "How far apart each pair starts (metres). They close in and fight anyway.", 2, 15, 4, 1,
    function(v) distance = v end)
menu.toggle(root, "They Attack You Too", {}, "Off: they leave you alone. On: you're everyone's enemy as well.",
    function(on) attack_you = on end, false)
menu.toggle(root, "Clear the Fallen", {}, "Remove a fighter 30 s after it goes down (else bodies stay until Clear All Duels).",
    function(on) clear_fallen = on end, false)
menu.action(root, "Spawn Duel", {}, "Add pairs of armed NPCs in front of you with the settings above. Press it as often "
    .. "as you like; new pairs join the brawl.", spawn)
menu.action(root, "Clear All Duels", {}, "Remove every fighter spawned by this page (all pairs, alive or down).", clear)
local state_row = menu.readonly(root, "State", "No duels")
local state_row_text = "No duels"

-- ---- every frame -------------------------------------------------------------------------------------------------
util.create_tick_handler(function()
    local now = util.current_time_millis()
    local kept, alive = {}, 0
    for _, d in ipairs(duels) do
        if (d.a and entities.exists(d.a)) or (d.b and entities.exists(d.b)) then kept[#kept + 1] = d end
    end
    duels = kept
    for _, d in ipairs(duels) do
        local a_up, b_up = standing(d.a), standing(d.b)
        if a_up then alive = alive + 1 end
        if b_up then alive = alive + 1 end
        if not a_up and d.a and not d.a_down then d.a_down = now end
        if not b_up and d.b and not d.b_down then d.b_down = now end
        if clear_fallen then
            if not a_up and d.a and now - d.a_down > FALLEN_FOR then remove_fighter(d.a) d.a = nil end
            if not b_up and d.b and now - d.b_down > FALLEN_FOR then remove_fighter(d.b) d.b = nil end
        end
        if (not a_up or not b_up) and (a_up or b_up) and not d.reported then
            d.reported = true
            util.log("duel: " .. (a_up and "A" or "B") .. " won its pair")
        end
        if (a_up or b_up) and now >= d.next_task then
            d.next_task = now + 2000
            if a_up then keep_fighting(d.a, d.b, true) end
            if b_up then keep_fighting(d.b, d.a, false) end
        end
    end
    local text = #duels == 0 and (pending > 0 and "Spawning..." or "No duels")
        or string.format("%d pair(s), %d standing", #duels, alive)
    if text ~= state_row_text then
        state_row_text = text
        menu.set_value(state_row, text)
    end
    return true
end)

util.on_stop(clear)
