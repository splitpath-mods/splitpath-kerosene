#include "kerosene.h"
// Increased Mass, as Menyoo does it (set_vehicle_heavy_mass_tick): every frame you're moving, your vehicle is
// made unbreakable, repaired when damaged, glued down (friction 100) and the driver belted in; every vehicle it
// touches gets a push of your speed x 3.5 away from you, and your forward speed is put back so you plough on.
// Differences, because this game lacks the natives: the push goes along the line from your car to the other
// (there's no collision-normal native), and the seatbelt is ped flag 6 set TRUE (GTA V's 32 FALSE).
namespace vmass {
namespace {
bool g_on = false;
bool g_wasOn = false;
bool g_warned = false;
int g_strength = 1;  // index into kStrength
double g_nextLog = 0;
int g_pushes = 0;
float g_logSpeed = 0.f;
// The car and driver this toggle changed, so it can all be undone when it's turned off, you get out or change car.
Vehicle g_own{};
Ped g_ownDriver{};
constexpr float kStrength[] = {0.5f, 1.0f, 2.0f, 4.0f};
constexpr const char* kStrengthNames[] = {"Light (x0.5)", "Menyoo (x1)", "Strong (x2)", "Extreme (x4)"};
constexpr float kPush = 3.5f;       // Menyoo: speed x 3.5
constexpr float kMinSpeed = 0.5f;   // Menyoo: nothing below this
constexpr float kScan = 15.0f;      // long vehicles have their centre well away from the contact point
constexpr float kFriction = 100.0f;
constexpr float kFrictionDefault = 1.0f;
constexpr int kSeatbeltFlag = 6;    // PCF_DisableExitThroughWindscreen: TRUE = belted in
constexpr uint64_t kForwardSpeed = 0x60ED09180606D50Bull;
bool ready() {
    return game::nativeOk(0xCCC0F63B0EA170A2ull)      // APPLY_FORCE_TO_ENTITY
        && game::nativeOk(0xB3C37BDC65DCFB59ull)      // IS_ENTITY_TOUCHING_ENTITY
        && game::nativeOk(0x5ACC207E04945AEFull);     // GET_ENTITY_SPEED
}
void hold(const Vehicle& v, const Ped& driver) {
    // Menyoo's set_vehicle_invincible_on (proofs left out: the native takes other arguments here).
    VEHICLE::SET_VEHICLE_CAN_BREAK(v, FALSE);
    VEHICLE::SET_VEHICLE_CAN_BE_VISIBLY_DAMAGED(v, FALSE);
    VEHICLE::SET_VEHICLE_TYRES_CAN_BURST(v, FALSE);
    ENTITY::SET_ENTITY_CAN_BE_DAMAGED(v, FALSE);
    ENTITY::SET_ENTITY_INVINCIBLE(v, TRUE);
    // Repair(true): only when it has taken damage.
    if (VEHICLE::GET_VEHICLE_BODY_HEALTH(v) < 1000.f || VEHICLE::GET_VEHICLE_ENGINE_HEALTH(v) < 1000.f) {
        VEHICLE::SET_VEHICLE_FIXED(v);
        VEHICLE::SET_VEHICLE_ENGINE_HEALTH(v, 1000.f);
        VEHICLE::SET_VEHICLE_BODY_HEALTH(v, 1000.f);
        VEHICLE::SET_VEHICLE_PETROL_TANK_HEALTH(v, 1000.f);
        VEHICLE::SET_VEHICLE_UNDRIVEABLE(v, FALSE);
    }
    VEHICLE::SET_VEHICLE_FRICTION_OVERRIDE(v, kFriction);
    if (driver.valid()) {
        PED::SET_PED_CONFIG_FLAG(driver, kSeatbeltFlag, TRUE);
        PED::SET_PED_CAN_BE_KNOCKED_OFF_VEHICLE(driver, 1);
    }
}
void release() {
    if (g_own.valid() && game::exists(g_own)) {
        VEHICLE::SET_VEHICLE_CAN_BREAK(g_own, TRUE);
        VEHICLE::SET_VEHICLE_CAN_BE_VISIBLY_DAMAGED(g_own, TRUE);
        VEHICLE::SET_VEHICLE_TYRES_CAN_BURST(g_own, TRUE);
        ENTITY::SET_ENTITY_CAN_BE_DAMAGED(g_own, TRUE);
        ENTITY::SET_ENTITY_INVINCIBLE(g_own, FALSE);  // Indestructible puts its own back within half a second
        VEHICLE::SET_VEHICLE_FRICTION_OVERRIDE(g_own, kFrictionDefault);
    }
    if (g_ownDriver.valid() && game::exists(g_ownDriver)) {
        PED::SET_PED_CONFIG_FLAG(g_ownDriver, kSeatbeltFlag, FALSE);
        PED::SET_PED_CAN_BE_KNOCKED_OFF_VEHICLE(g_ownDriver, 0);
    }
    g_own = Vehicle{};
    g_ownDriver = Ped{};
}
}
bool& on() { return g_on; }
int& strength() { return g_strength; }
std::vector<std::string> strengthNames() { return {std::begin(kStrengthNames), std::end(kStrengthNames)}; }
bool supported() { return ready(); }
void tick(double now) {
    if (g_on != g_wasOn) {
        g_wasOn = g_on;
        util::log("mass: %s", g_on ? "on" : "off");
        if (!g_on) release();
    }
    if (!g_on) return;
    if (!ready()) {
        if (!g_warned) {
            g_warned = true;
            util::log("mass: the natives it needs are not in this game build");
        }
        return;
    }
    const Vehicle v = game::vehicle();
    if (!v.valid() || !game::exists(v)) {
        release();
        return;
    }
    Ped driver = VEHICLE::GET_PED_IN_VEHICLE_SEAT(v, -1);
    if (!driver.valid() || !game::exists(driver)) driver = Ped{};
    if (v != g_own || driver != g_ownDriver) {
        release();
        g_own = v;
        g_ownDriver = driver;
    }
    const float speed = ENTITY::GET_ENTITY_SPEED(v);
    if (speed < kMinSpeed) return;
    hold(v, driver);

    const Vector3 mine = game::coords(v);
    const Vector3 fwd = ENTITY::GET_ENTITY_FORWARD_VECTOR(v);
    // Forwards or in reverse: the speed is put back the same way (Menyoo always sets it forwards).
    const Vector3 vel = vh::invoke<Vector3>(0x95BE623A0D24F67Eull, v, FALSE);  // GET_ENTITY_SPEED_VECTOR, world
    const float sign = (vel.x * fwd.x + vel.y * fwd.y) < 0.f ? -1.f : 1.f;
    const int si = (g_strength >= 0 && g_strength < int(std::size(kStrength))) ? g_strength : 1;
    const float f = speed * kPush * kStrength[si];
    bool touched = false;
    for (const Vehicle& other : game::nearbyVehicles(kScan, 48)) {
        if (!other.valid() || other == v || !game::exists(other)) continue;
        if (!ENTITY::IS_ENTITY_TOUCHING_ENTITY(v, other)) continue;
        const Vector3 at = game::coords(other);
        float dx = at.x - mine.x, dy = at.y - mine.y;
        const float len = std::sqrt(dx * dx + dy * dy);
        if (len < 0.05f) continue;
        dx /= len;
        dy /= len;
        // Every frame it touches, like Menyoo: a push away from you, applied at its centre of mass.
        ENTITY::APPLY_FORCE_TO_ENTITY(other, 1, game::vec(dx * f, dy * f, 0.f), game::vec(0, 0, 0), 0,
                                     FALSE, TRUE, TRUE, FALSE, TRUE);
        touched = true;
        ++g_pushes;
    }
    // Menyoo: SetForwardSpeed(speed) on contact, so the hit doesn't slow you.
    if (touched && game::nativeOk(kForwardSpeed)) VEHICLE::SET_VEHICLE_FORWARD_SPEED(v, sign * speed, FALSE);
    if (touched) g_logSpeed = std::max(g_logSpeed, speed);
    if (g_pushes > 0 && now >= g_nextLog) {
        util::log("mass: %d push(es), up to %.1f m/s, x%.1f", g_pushes, g_logSpeed, kStrength[si]);
        g_pushes = 0;
        g_logSpeed = 0.f;
        g_nextLog = now + 1.0;
    }
}
}
