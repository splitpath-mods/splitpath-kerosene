#include "kerosene.h"
namespace police {
namespace {
bool g_on = false;
bool g_wasOn = false;
int g_level = 1;
const float kDensity[] = {1.5f, 2.0f, 3.0f};
const char* const kNames[] = {"x1.5", "x2", "x3"};
constexpr int kLevels = int(sizeof(kDensity) / sizeof(kDensity[0]));
int level() { return (g_level >= 0 && g_level < kLevels) ? g_level : 0; }
}
int buildMenu() {
    const int id = ui::create("Police Traffic", "police_traffic");
    std::vector<std::string> levels(kNames, kNames + kLevels);
    // The density multipliers are per-frame values the game drops on its own once tick stops setting
    // them, so turning this off needs no undo here.
    ui::get(id)
        .toggle("Police Traffic", &g_on,
                "More patrol cars in ordinary traffic: raises the ambient traffic the game creates (and enables random "
                "police when it is turned on), so its own patrol spawning has more to work with. It does not create "
                "vehicles itself.")
        .list("Presence", &g_level, levels,
              "How far the traffic is raised while it's on. Most traffic the game already had stays; lower World > "
              "Traffic Density instead if you also want the existing cars thinned.")
        .info("Note", "The police share of traffic is the game's own data, which a plugin cannot change; this raises "
              "the traffic that share is applied to.", [] {
            return g_on ? util::fmt("on, traffic %s", kNames[level()]) : std::string("off");
        });
    return id;
}
void tick(double now) {
    (void)now;
    if (g_on != g_wasOn) {
        g_wasOn = g_on;
        // A switch, not a per-frame value: set once when this is turned on. It is not held, so it does not
        // fight World > No Random Police or a story script that turns random police off on purpose.
        if (g_on) PED::SET_CREATE_RANDOM_COPS(TRUE);
        util::log("police traffic: %s", g_on ? kNames[level()] : "off");
    }
    if (!g_on) return;
    const float m = kDensity[level()];
    VEHICLE::SET_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(m);
    VEHICLE::SET_RANDOM_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(m);
    VEHICLE::SET_PARKED_VEHICLE_DENSITY_MULTIPLIER_THIS_FRAME(m);
}
}
