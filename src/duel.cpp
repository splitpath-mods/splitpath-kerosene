// Kerosene - Duel: armed NPCs that fight each other. Each press of Spawn Duel adds one or more pairs (Fighter A vs
// Fighter B); every pair stays until Clear All Duels. Team mode: all A fighters against all B fighters. Free-for-all:
// everyone against everyone. Fighter A and Fighter B each have their own page (model, weapons, health, accuracy, skill,
// style), built by one function, so a setting added there applies to both.
// Weapons go through weapons::armNpc (the game's inventory give): the game's cheat collections left NPCs unarmed.
#include "kerosene.h"

#include <random>

namespace duel {
namespace {
// ---- settings --------------------------------------------------------------------------------------------------
struct Side {
    int model = 0;  // 0 random ped, 1 custom model
    uint64_t customKey = 0;
    std::string customName;
    int weapon = 0;      // a kit (game::kWeaponSetNames), then kUnarmed(), then kExact()
    uint32_t exact = 0;  // the weapon for kExact()
    int health = 0;      // kHealthNames
    int accuracy = 60;
    int skill = 2;  // Poor, Average, Professional
    int style = 2;  // Hold Ground, Defensive, Advance
};
Side g_side[2];
int g_mode = 0;  // 0 team, 1 free-for-all
int g_pairsPerSpawn = 1;
int g_distance = 4;
bool g_attackYou = false;
bool g_clearFallen = false;

const char* const kSideName[2] = {"Fighter A", "Fighter B"};
const char* const kHealthNames[] = {"Normal", "Tough (2x)", "Tank (4x)"};
const int kHealthValue[] = {200, 400, 800};
const std::vector<std::string> kModelNames = {"Random Ped", "Custom Model"};
const std::vector<std::string> kModes = {"Team A vs Team B", "Free-for-all"};
const std::vector<std::string> kSkills = {"Poor", "Average", "Professional"};
const std::vector<std::string> kStyles = {"Hold Ground", "Defensive", "Advance"};
int kUnarmed() { return game::kWeaponSetCount; }
int kExact() { return game::kWeaponSetCount + 1; }

// ---- state -----------------------------------------------------------------------------------------------------
struct Pair {
    Ped a, b;
    double nextTask = 0, aDown = 0, bDown = 0;
    bool reported = false;
};
std::vector<Pair> g_duels;
int g_pending = 0;          // pairs queued or being made, counted against kMaxPairs
unsigned g_generation = 0;  // bumped by Clear: a spawn job that started before it throws its fighters away
constexpr int kMaxPairs = 16;
constexpr int kTriesPerFighter = 3;
constexpr double kFallenFor = 30.0;
const char* const kFallback[2] = {"s_m_x_aa_privatesecurityhighend_00", "s_m_x_aa_elitecoastguardheavy_00"};

int g_sideMenu = -1, g_pickMenu = -1, g_pickCatMenu = -1;
int g_editSide = 0;      // the side the Fighter page shows
std::string g_pickCat;   // the category the weapon picker shows

std::mt19937& rng() {
    static std::mt19937 r{std::random_device{}()};
    return r;
}

std::string weaponLabel(const Side& s) {
    if (s.weapon >= 0 && s.weapon < game::kWeaponSetCount) return game::kWeaponSetNames[s.weapon];
    if (s.weapon == kExact() && s.exact) return weapons::weaponName(s.exact);
    return "Unarmed";
}
// What this fighter carries, resolved per fighter (random kits differ). Worker fiber.
std::vector<uint32_t> weaponsFor(const Side& s) {
    if (s.weapon >= 0 && s.weapon < game::kWeaponSetCount) return weapons::npcKit(game::kWeaponSetNames[s.weapon]);
    if (s.weapon == kExact() && s.exact) return {s.exact};
    return {};
}

bool avoided(uint64_t key, const std::vector<uint64_t>& avoid) {
    return std::find(avoid.begin(), avoid.end(), key) != avoid.end();
}
// A random human ped from the game's own list: no animals, not the player models, none of `avoid`.
uint64_t randomPedModel(std::string* name, const std::vector<uint64_t>& avoid) {
    const std::vector<models::Model>& all = models::list(models::PEDS);
    std::vector<size_t> pool;
    pool.reserve(all.size());
    for (size_t i = 0; i < all.size(); ++i) {
        const models::Model& m = all[i];
        if (!m.key || m.state < 0 || avoided(m.key, avoid)) continue;
        const std::string c = util::lower(m.category);
        if (c.rfind("animals", 0) == 0 || c.rfind("player", 0) == 0) continue;
        pool.push_back(i);
    }
    while (!pool.empty()) {  // without replacement: unchecked models that aren't peds run out cleanly
        const size_t at = std::uniform_int_distribution<size_t>(0, pool.size() - 1)(rng());
        const models::Model& m = all[pool[at]];
        pool[at] = pool.back();
        pool.pop_back();
        if (m.state == 0 && !game::modelIsPed(m.key)) continue;
        *name = models::prettyName(m.name);
        return m.key;
    }
    for (const char* fallback : kFallback) {
        const uint64_t key = util::modelKey(fallback);
        if (!key || avoided(key, avoid)) continue;
        *name = models::prettyName(fallback);
        return key;
    }
    return 0;
}
uint64_t modelFor(const Side& s, std::string* name, const std::vector<uint64_t>& avoid) {
    if (s.model == 1 && s.customKey) {
        *name = s.customName;
        return avoided(s.customKey, avoid) ? 0 : s.customKey;
    }
    return randomPedModel(name, avoid);
}

void removeFighter(Ped& p) {
    if (p.valid() && game::exists(p)) {
        Ped t = p;
        if (!game::deleteEntity(t) && game::exists(p)) {
            // Could not delete it (in a vehicle, or a scene has it): hand it back to the game, not a mission entity forever.
            Ped ref = p;
            ENTITY::SET_ENTITY_AS_NO_LONGER_NEEDED(reinterpret_cast<Any>(&ref));
        }
    }
    p = Ped{};
}
bool standing(const Ped& p) { return p.valid() && game::exists(p) && !ENTITY::IS_ENTITY_DEAD(p); }

uint32_t groupA() { static const uint32_t h = util::joaat("KEROSENE_DUEL_A"); return h; }
uint32_t groupB() { static const uint32_t h = util::joaat("KEROSENE_DUEL_B"); return h; }

// Who hates whom: rivals always; in free-for-all a side hates itself too. You: left alone, or hated both ways.
void setRelations(const Ped& me, int mode, bool attackYou) {
    const uint32_t a = groupA(), b = groupB();
    PED::SET_RELATIONSHIP_BETWEEN_GROUPS(5, a, b);
    PED::SET_RELATIONSHIP_BETWEEN_GROUPS(5, b, a);
    PED::SET_RELATIONSHIP_BETWEEN_GROUPS(mode == 1 ? 5 : 1, a, a);
    PED::SET_RELATIONSHIP_BETWEEN_GROUPS(mode == 1 ? 5 : 1, b, b);
    const uint32_t mine = uint32_t(PED::GET_PED_RELATIONSHIP_GROUP_HASH(me));
    if (!mine) return;
    const int rel = attackYou ? 5 : 3;
    for (uint32_t g : {a, b}) {
        PED::SET_RELATIONSHIP_BETWEEN_GROUPS(rel, mine, g);
        PED::SET_RELATIONSHIP_BETWEEN_GROUPS(rel, g, mine);
    }
}

// Combat settings and health for one fighter (its weapons are given by armNpc).
void prepare(const Ped& p, const Side& s) {
    if (!game::exists(p)) return;
    namespace cb = engine::combat;
    cb::Style st;
    st.ability = cb::Ability(std::clamp(s.skill, 0, 2));
    st.movement = s.style == 0 ? cb::Movement::Stationary : s.style == 1 ? cb::Movement::Defensive : cb::Movement::WillAdvance;
    st.range = cb::Range::Far;
    st.targetLoss = cb::TargetLoss::NeverLoseTarget;
    st.on = {cb::Flag::AlwaysFight, cb::Flag::CanChaseTargetOnFoot, cb::Flag::CanFightArmedPedsWhenNotArmed,
             cb::Flag::DisableFleeFromCombat, cb::Flag::DisablePinnedDown};
    st.off = {cb::Flag::AlwaysFlee, cb::Flag::CanBeOverwhelmed};
    cb::apply(toHandle(p), st);
    PED::SET_PED_ACCURACY(p, std::clamp(s.accuracy, 0, 100));
    const int hp = kHealthValue[std::clamp(s.health, 0, 2)];
    ENTITY::SET_ENTITY_MAX_HEALTH(p, hp);
    ENTITY::SET_ENTITY_HEALTH(p, hp, Ped{}, FALSE, FALSE);
    PED::SET_PED_KEEP_TASK(p, TRUE);
}

// Keeps p on a living enemy: its partner first (team mode), else the nearest standing fighter it may fight; you, when
// They Attack You is on and nobody else is left.
void keepFighting(const Ped& p, const Ped& partner, bool sideA) {
    Ped foe = (g_mode == 0 && standing(partner)) ? partner : Ped{};
    if (!foe.valid()) {
        const Vector3 at = game::coords(p);
        float best = 1e9f;
        for (const Pair& o : g_duels)
            for (int k = 0; k < 2; ++k) {
                const Ped& cand = k ? o.b : o.a;
                if (cand == p || !standing(cand)) continue;
                if (g_mode == 0 && (k == 1) != sideA) continue;  // team mode: only the other side
                const float d = game::dist(at, game::coords(cand));
                if (d < best) best = d, foe = cand;
            }
    }
    if (!foe.valid() && g_attackYou) foe = game::me();
    if (!foe.valid()) return;
    if (engine::ped::inCombatWith(toHandle(p), toHandle(foe))) return;  // re-tasking restarts the fight
    TASK::TASK_COMBAT_PED(p, foe, 0, 0, 0, 0);
}

void clear() {
    ++g_generation;
    for (Pair& d : g_duels) {
        removeFighter(d.a);
        removeFighter(d.b);
    }
    g_duels.clear();
}

// One pair, on the worker. False: nothing made (the reason is logged).
bool spawnPair(const Side side[2], int index, int distance, unsigned gen) {
    const Ped me = game::me();
    if (!me.valid()) return false;
    Ped made[2];
    std::string madeName[2];
    std::vector<uint64_t> avoid;
    for (int i = 0; i < 2 && gen == g_generation; ++i) {
        for (int attempt = 0; attempt < kTriesPerFighter && !made[i].valid(); ++attempt) {
            std::string nm;
            const uint64_t key = modelFor(side[i], &nm, avoid);
            if (!key) break;
            if (side[i].model == 0) avoid.push_back(key);  // tried: not again, and not the other fighter's model
            if (!game::loadModel(key, 6000)) {
                util::log("duel: model %s did not load", nm.c_str());
                continue;
            }
            // Placed after the load: you may have moved meanwhile. Pairs line up ahead of you, 2.5 m apart.
            Vector3 at = game::offset(me, float(i ? distance : -distance) * 0.5f, 3.0f + 2.5f * float(index), 0.0f);
            float z = 0;
            if (game::groundZ(at, &z) && std::fabs(z - at.z) < 4.f) at.z = z;
            Ped p;
            const bool ok = game::createPed(key, at, game::heading(me), &p);
            game::releaseModel(key);
            if (!ok || !game::exists(p)) {
                util::log("duel: could not create %s", nm.c_str());
                continue;
            }
            if (!PED::IS_PED_HUMAN(p)) {
                util::log("duel: %s is not a human ped, trying another", nm.c_str());
                removeFighter(p);
                continue;
            }
            ENTITY::SET_ENTITY_AS_MISSION_ENTITY(p, TRUE, TRUE);  // no clean-up: stays until Clear All Duels
            PED::SET_PED_RELATIONSHIP_GROUP_HASH(p, i ? groupB() : groupA());
            made[i] = p;
            madeName[i] = nm;
        }
    }
    if (gen != g_generation || !made[0].valid() || !made[1].valid()) {
        for (Ped& p : made) removeFighter(p);
        return false;
    }
    for (int i = 0; i < 2; ++i) {
        prepare(made[i], side[i]);
        weapons::armNpc(made[i], weaponsFor(side[i]));  // waits a few frames per weapon
    }
    if (gen != g_generation) {  // Clear pressed while they were being armed
        for (Ped& p : made) removeFighter(p);
        return false;
    }
    TASK::TASK_COMBAT_PED(made[0], made[1], 0, 0, 0, 0);
    TASK::TASK_COMBAT_PED(made[1], made[0], 0, 0, 0, 0);
    Pair d{};
    d.a = made[0];
    d.b = made[1];
    d.nextTask = util::now() + 2.0;
    g_duels.push_back(d);
    util::log("duel %zu: %s (%s) vs %s (%s)", g_duels.size(), madeName[0].c_str(), weaponLabel(side[0]).c_str(),
              madeName[1].c_str(), weaponLabel(side[1]).c_str());
    return true;
}

void spawn() {
    const int room = kMaxPairs - int(g_duels.size()) - g_pending;
    if (room <= 0) return util::notify("That's %d duels: Clear All Duels first", kMaxPairs);
    for (int i = 0; i < 2; ++i)
        if (g_side[i].model == 1 && !g_side[i].customKey) return util::notify("%s: pick a Custom Model first", kSideName[i]);
    const int n = std::min(std::clamp(g_pairsPerSpawn, 1, 5), room);
    const int distance = g_distance, mode = g_mode;
    const bool attackYou = g_attackYou;
    const unsigned gen = g_generation;
    g_pending += n;
    const bool queued = jobs::post(n == 1 ? "Spawning a duel" : "Spawning duels", [side0 = g_side[0], side1 = g_side[1], n, distance,
                                                                                    mode, attackYou, gen] {
        const Side sides[2] = {side0, side1};
        setRelations(game::me(), mode, attackYou);
        int made = 0;
        for (int i = 0; i < n; ++i) {
            --g_pending;
            if (gen != g_generation || int(g_duels.size()) >= kMaxPairs) continue;
            made += spawnPair(sides, i, distance, gen) ? 1 : 0;
        }
        if (gen != g_generation) return;
        if (!made) return util::notify("Couldn't spawn the duel (see the log)");
        const std::string a = weaponLabel(side0), b = weaponLabel(side1);
        if (made == 1) util::notify("Duel: %s vs %s", a.c_str(), b.c_str());
        else util::notify("%d duels: %s vs %s", made, a.c_str(), b.c_str());
    });
    if (!queued) g_pending -= n;
}

// ---- pages -----------------------------------------------------------------------------------------------------
void buildSidePage(ui::Menu& m) {
    Side& s = g_side[g_editSide];
    m.title = kSideName[g_editSide];
    std::vector<std::string> weaponsL(game::kWeaponSetNames, game::kWeaponSetNames + game::kWeaponSetCount);
    weaponsL.push_back("Unarmed");
    weaponsL.push_back("Exact Weapon");
    std::vector<std::string> health(kHealthNames, kHealthNames + 3);
    m.list("Model", &s.model, kModelNames, "Random Ped: a different person from the game's ped list every time (no animals). "
           "Custom Model: the model you name below.")
        .action("Custom Model...", "Type a ped model name (or a 0x key) for Custom Model.", [] {
            Side& cur = g_side[g_editSide];
            ui::textInput("Ped model name or 0x key:", cur.customName, [](const std::string& typed) {
                const std::string t = util::trim(typed);
                if (t.empty()) return;
                Side& c = g_side[g_editSide];
                const bool hex = t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X');
                c.customKey = hex ? strtoull(t.c_str() + 2, nullptr, 16) : util::modelKey(t);
                c.customName = t;
                c.model = 1;
                ui::refresh();
            });
        })
        .val([] { const Side& c = g_side[g_editSide]; return c.customName.empty() ? std::string("-") : c.customName; })
        .list("Weapons", &s.weapon, weaponsL,
              "A built-in loadout (several weapons), Random Loadout, Gun + Sidearm (a long gun, a pistol and a melee weapon), "
              "Random Gun, one random weapon of a category, Unarmed, or the Exact Weapon you pick below.")
        .link("Pick Exact Weapon", g_pickMenu, "Choose one weapon by category and name; Weapons switches to Exact Weapon.")
        .val([] { const Side& c = g_side[g_editSide]; return c.exact ? weapons::weaponName(c.exact) : std::string("-"); })
        .list("Health", &s.health, health, "How much punishment this fighter takes.")
        .integer("Accuracy", &s.accuracy, 0, 100, 5, "%d%%", "How often its shots hit.")
        .list("Skill", &s.skill, kSkills, "The game's combat ability: how well it uses cover, aims and moves under fire.")
        .list("Style", &s.style, kStyles, "Hold Ground: shoots from where it stands. Defensive: keeps its distance. Advance: closes in.")
        .action("Copy to the Other Fighter", "Give the other fighter these same settings.", [] {
            g_side[1 - g_editSide] = g_side[g_editSide];
            util::notify("%s now matches %s", kSideName[1 - g_editSide], kSideName[g_editSide]);
        });
}

void buildPickers() {
    g_pickMenu = ui::create("Pick a Weapon", "duel_weapon");
    g_pickCatMenu = ui::create("Weapons", "duel_weapon_cat");
    ui::get(g_pickMenu).rebuild = [](ui::Menu& m) {
        for (const std::string& c : weapons::npcCategories()) {
            const std::string cat = c;
            const size_t n = weapons::npcWeaponsIn(cat).size();
            m.link(cat, g_pickCatMenu, util::fmt("%zu weapons.", n), [cat] { g_pickCat = cat; })
                .val([n] { return util::fmt("%zu", n); });
        }
    };
    ui::get(g_pickCatMenu).rebuild = [](ui::Menu& m) {
        m.title = g_pickCat;
        for (const auto& w : weapons::npcWeaponsIn(g_pickCat)) {
            const uint32_t h = w.second;
            const std::string name = w.first;
            m.action(name, util::fmt("Give %s this weapon. 0x%08X.", kSideName[g_editSide], h), [h, name] {
                Side& s = g_side[g_editSide];
                s.exact = h;
                s.weapon = kExact();
                util::notify("%s: %s", kSideName[g_editSide], name.c_str());
                ui::pop();
                ui::pop();
            }).val([h] { return g_side[g_editSide].exact == h ? std::string("Picked") : std::string(); });
        }
    };
}
}  // namespace

int buildMenu() {
    const int id = ui::create("Duel", "duel");
    g_sideMenu = ui::create("Fighter", "duel_fighter");
    buildPickers();
    g_side[0].weapon = 1;  // Close Quarters against Marksman to start
    g_side[1].weapon = 2;
    ui::get(g_sideMenu).rebuild = [](ui::Menu& m) { buildSidePage(m); };
    ui::get(id).rebuild = [](ui::Menu& m) {
        for (int i = 0; i < 2; ++i)
            m.link(kSideName[i], g_sideMenu, util::fmt("%s's model, weapons, health, accuracy, skill and style.", kSideName[i]),
                   [i] { g_editSide = i; })
                .val([i] { return weaponLabel(g_side[i]); });
        m.list("Mode", &g_mode, kModes, "Team: every Fighter A against every Fighter B. Free-for-all: everyone against everyone.")
            .integer("Pairs per Spawn", &g_pairsPerSpawn, 1, 5, 1, "%d", "How many pairs one press of Spawn Duel adds.")
            .integer("Distance", &g_distance, 2, 15, 1, "%d m", "How far apart each pair starts. They close in and fight anyway.")
            .toggle("They Attack You Too", &g_attackYou, "Off: they leave you alone. On: you're everyone's enemy as well.")
            .toggle("Clear the Fallen", &g_clearFallen, "Remove a fighter 30 s after it goes down (else bodies stay until Clear All Duels).")
            .action("Spawn Duel", "Add pairs of armed NPCs in front of you with the settings above. Press it as often as you like; "
                    "new pairs join the brawl.", [] { spawn(); })
            .action("Clear All Duels", "Remove every fighter spawned by this page (all pairs, alive or down).", [] { clear(); })
            .info("State", "How many pairs are running and how many fighters are still up.", [] {
                int alive = 0;
                for (const Pair& d : g_duels)
                    for (const Ped& p : {d.a, d.b})
                        if (standing(p)) ++alive;
                if (g_duels.empty()) return std::string(g_pending ? "Spawning..." : "No duels");
                return util::fmt("%zu pair(s), %d fighter(s) standing", g_duels.size(), alive);
            });
    };
    return id;
}

void tick() {
    if (g_duels.empty()) return;
    const double now = util::now();
    // Pairs whose fighters are both gone (removed by something else, or cleared as fallen) are dropped.
    g_duels.erase(std::remove_if(g_duels.begin(), g_duels.end(),
                                 [](const Pair& d) {
                                     return !(d.a.valid() && game::exists(d.a)) && !(d.b.valid() && game::exists(d.b));
                                 }),
                  g_duels.end());
    for (Pair& d : g_duels) {
        const bool aUp = standing(d.a), bUp = standing(d.b);
        if (!aUp && d.a.valid() && d.aDown == 0) d.aDown = now;
        if (!bUp && d.b.valid() && d.bDown == 0) d.bDown = now;
        if (g_clearFallen) {
            if (!aUp && d.a.valid() && now - d.aDown > kFallenFor) removeFighter(d.a);
            if (!bUp && d.b.valid() && now - d.bDown > kFallenFor) removeFighter(d.b);
        }
        if ((!aUp || !bUp) && !d.reported && (aUp || bUp)) {
            d.reported = true;
            util::log("duel: %s won its pair", aUp ? "A" : "B");
        }
        if (!aUp && !bUp) continue;
        if (now < d.nextTask) continue;
        d.nextTask = now + 2.0;
        if (aUp) keepFighting(d.a, d.b, true);
        if (bUp) keepFighting(d.b, d.a, false);
    }
}

}  // namespace duel
