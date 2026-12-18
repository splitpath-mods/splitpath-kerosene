// Kerosene - Lua scripts (lua_api.cpp): runs mods\Kerosene\scripts\*.lua in story mode.
//
// Each script gets its own Lua 5.4 state (third_party/lua, compiled as C++ so a Lua error unwinds like an exception).
// Everything a script does runs as Lua coroutines on the UI fiber, resumed by luaapi::tick once a frame:
// util.yield(ms) gives the frame back, and spawning (which waits for the game) goes to the worker fiber as a job
// while the coroutine waits for it. A coroutine that runs 2 s without yielding is stopped, so a script can't hang
// the game.
//
// The API (menu, util, entities, players, memory, v3) is Kerosene's own and offline only: there are no players other than you. The natives are
// Kerosene\lua\natives.lua, made from the SDK's natives.h by tools/gen_lua_natives.py, and bound here with the
// argument letters it records. See docs/LUA.md.
#include "kerosene.h"

#include <deque>
#include <memory>
#include <unordered_map>

#include "../third_party/lua/lua.h"
#include "../third_party/lua/lauxlib.h"
#include "../third_party/lua/lualib.h"

#ifdef _WIN32
#include <shellapi.h>
#else
#include <strings.h>
#endif

extern bool g_unloaded;  // main.cpp

namespace luaapi {
namespace {

constexpr double kRunawaySeconds = 2.0;  // a coroutine that runs this long without util.yield is stopped
constexpr size_t kMaxThreads = 512;
constexpr int kMaxPages = 64;
constexpr size_t kMaxRows = 400;
constexpr size_t kMaxBlocks = 4096;
// util.api_version: 2 = directx, filesystem, keys, entity helpers, native_info, sandbox; 3 = saved menu values,
// hotkeys, colour rows, frame time, sharing between scripts
// 4 = events, built-in menu controls, textures and debugging
constexpr int kApiVersion = 5;
constexpr size_t kMaxHandlers = 64;
constexpr size_t kMaxTextures = 128;  // ViceHook has no texture release call
constexpr size_t kMaxScriptTextures = 32;
constexpr int kMaxHotkeys = 64;     // util.register_hotkey, per script
constexpr int kMaxValueNodes = 20000;  // util.share / util.call: values copied between scripts
constexpr int kMaxValueDepth = 16;
const char* const kEntityMt = "Kerosene.Entity";
const char* const kV3Mt = "Kerosene.v3";

enum class RowKind : uint8_t { Action, Toggle, Int, Float, List, Link, Divider, Readonly, Text, Colour };

// A key with modifiers: "F5", "Ctrl+F5", "Shift+Alt+K". vk 0 is none.
enum : uint8_t { kModCtrl = 1, kModShift = 2, kModAlt = 4 };
struct Combo {
    int vk = 0;
    uint8_t mods = 0;
};

struct Row {
    RowKind kind = RowKind::Action;
    std::string label, desc;
    int fn = LUA_NOREF;  // callback in the script's registry
    bool b = false;
    int i = 0, imin = 0, imax = 0, istep = 1;
    float f = 0, fmin = 0, fmax = 0, fstep = 0.01f;
    std::vector<std::string> opts;
    std::vector<lua_Integer> values;  // List: what the callback gets for each option
    std::string text;                 // Readonly: the value; Text: the text
    int page = -1;                    // Link, Colour: the page it opens
    bool visible = true, removed = false;
    std::string key;                  // its name in the script's state file: "Page/Label", or menu.persist's
    bool persist = false;             // menu.persist: its value is saved and comes back next time
    Combo hotkey;                     // menu.set_hotkey: the script's key for it (Action, Toggle)
    int userVk = 0;                   // the key you set in its Hotkeys page: 0 the script's, -1 none
    float col[4] = {1, 1, 1, 1};      // Colour: r, g, b, a (0..1)
    bool alpha = true;                // Colour: has an opacity slider
    Row* colourOf = nullptr;          // a slider (or the hex row) on a colour row's page
    int comp = 0;                     // which: 0-3 r g b a, 4 the hex row
    Row* parts[5] = {};               // Colour: its slider and hex rows
};

struct Page {
    std::string title;
    int ui = -1;
    bool category = false;  // only the UI page is shared
    std::vector<std::unique_ptr<Row>> rows;
};

struct Thread {
    lua_State* th = nullptr;
    int ref = LUA_NOREF;
    double wakeAt = 0;
    int nargs = 0;       // arguments waiting on its stack for the first resume
    bool console = false;
    bool main = false;   // the script's main chunk: an error there stops the script
};

enum class Event { Enter, Exit, Died, Respawned, Wanted, Set, Removed, Started, Stopped, Count };
struct Handler {
    Event event;
    lua_Integer id;
    int fn;
};

struct Script {
    std::string name;    // "vehicle_theft" (the file without .lua)
    std::wstring path;
    bool present = true;  // the file is in the folder
    bool on = false;      // the row's switch
    bool running = false;
    bool stopAsked = false;
    bool dirty = false;   // its pages changed: rebuilt at the end of the frame
    lua_State* L = nullptr;
    std::deque<Page> pages;
    std::vector<Thread> threads;
    std::vector<int> stopFns;
    std::vector<void*> blocks;  // memory.alloc
    std::string lastError;
    int gen = 0;          // bumped on every start and stop: callbacks and jobs of an earlier run do nothing
    bool mainLoaded = false;
    bool nativesLoaded = false;
    bool unrestricted = false;
    std::vector<Handler> handlers;
    lua_Integer nextHandler = 1;
    std::vector<int> textures;  // indexes into the shared cache
    // util.register_hotkey: id, key, function
    struct Hotkey {
        int id = 0;
        Combo combo;
        int fn = LUA_NOREF;
    };
    std::vector<Hotkey> hotkeys;
    int nextHotkey = 1;
    std::unordered_map<std::string, int> exports;  // util.expose: name -> function
    bool busy = false;    // its Lua is running now (util.call into it would re-enter it)
    double cpuFrame = 0;  // seconds of Lua this frame
    double cpuAvg = 0, cpuPeak = 0;  // ms per frame: smoothed, and the recent worst
    util::Ini state;      // scripts\state\<name>.ini: menu.persist values and your hotkeys
    std::string stateSaved;  // what the file holds, to write it only when something changed
    double stateCheckAt = 0;
    int hotkeyUi = -1;    // its Hotkeys page in Manage Scripts
    bool offered = false; // in the folder when the scripts last started or were reloaded (Reload Scripts starts the rest)
};

struct JobResult {
    bool done = false, ok = false;
    Entity e;
};

std::deque<std::unique_ptr<Script>> g_scripts;  // never erased: menu rows point at them
std::vector<int> g_freeUi;                       // ui pages to reuse
std::unordered_map<int, std::pair<Script*, int>> g_uiOwner;  // ui page -> (script, page index)
std::unordered_map<int, JobResult> g_jobs;
int g_nextJob = 1;
struct Category {
    const char* name;
    int ui = -1;
};
Category g_categories[] = {{"Vehicles"}, {"Peds"}, {"World"}, {"Player"}, {"Misc"}};
int g_listId = -1, g_nativeId = -1, g_manageId = -1;
bool g_listDirty = false;
std::vector<int> g_released;  // pages of scripts that stopped this frame: rebuilt if one is on screen
// Starts, stops and reloads asked for from the menu run in luaapi::tick, never inside the menu's own callback (a
// start creates menu pages, which can move the menu list that callback lives in).
enum class Ask : uint8_t { Start, Stop, Reload };
std::vector<std::pair<Script*, Ask>> g_asks;
bool g_autoStarted = false;
double g_resumeAt = 0;

std::wstring scriptsDir() {
    const std::wstring d = util::dataDir() + L"scripts\\";
    CreateDirectoryW(d.c_str(), nullptr);
    return d;
}
std::wstring runningFile() { return scriptsDir() + L"running.txt"; }

Script* S(lua_State* L) { return *static_cast<Script**>(lua_getextraspace(L)); }

bool readAll(const std::wstring& path, std::string* out) {
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return false;
    char buf[65536];
    size_t n;
    out->clear();
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out->append(buf, n);
    fclose(f);
    return true;
}

int icmp(const char* a, const char* b) {
#ifdef _WIN32
    return _stricmp(a, b);
#else
    return strcasecmp(a, b);
#endif
}

// ---- crash guards ------------------------------------------------------------------------------------------
// No C++ objects in these two: __try can't sit in a function that unwinds.
#ifdef _WIN32
bool safeNativeCall(uint64_t** out) {
    __try {
        *out = nativeCall();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool safeCopy(void* dst, const void* src, size_t n) {
    __try {
        memcpy(dst, src, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
#else
bool safeNativeCall(uint64_t** out) {
    *out = nativeCall();
    return true;
}
bool safeCopy(void* dst, const void* src, size_t n) {
    memcpy(dst, src, n);
    return true;
}
#endif

// ---- values --------------------------------------------------------------------------------------------------
// The same entity is always the same userdata (a weak cache), so == and table keys work as they do with numbers.
void pushEntity(lua_State* L, const Entity& e) {
    if (!e.valid()) {
        lua_pushnil(L);
        return;
    }
    lua_getfield(L, LUA_REGISTRYINDEX, "Kerosene.entities");
    lua_pushlstring(L, reinterpret_cast<const char*>(&e), sizeof(Entity));
    lua_pushvalue(L, -1);
    lua_rawget(L, -3);  // cache key value
    if (!lua_isnil(L, -1)) {
        lua_replace(L, -3);
        lua_pop(L, 1);
        return;
    }
    lua_pop(L, 1);
    auto* p = static_cast<Entity*>(lua_newuserdatauv(L, sizeof(Entity), 0));
    *p = e;
    luaL_setmetatable(L, kEntityMt);
    lua_pushvalue(L, -2);
    lua_pushvalue(L, -2);
    lua_rawset(L, -5);  // cache[key] = entity
    lua_replace(L, -3);
    lua_pop(L, 1);
}

Entity toEntity(lua_State* L, int idx) {
    switch (lua_type(L, idx)) {
    case LUA_TNONE: case LUA_TNIL: return Entity{};
    case LUA_TBOOLEAN: if (!lua_toboolean(L, idx)) return Entity{}; break;
    case LUA_TNUMBER: if (lua_tonumber(L, idx) == 0) return Entity{}; break;
    case LUA_TUSERDATA:
        if (auto* p = static_cast<Entity*>(luaL_testudata(L, idx, kEntityMt))) return *p;
        break;
    }
    luaL_argerror(L, idx, "an entity (or nil)");
    return Entity{};
}

void pushV3(lua_State* L, float x, float y, float z) {
    lua_createtable(L, 0, 3);
    lua_pushnumber(L, x);
    lua_setfield(L, -2, "x");
    lua_pushnumber(L, y);
    lua_setfield(L, -2, "y");
    lua_pushnumber(L, z);
    lua_setfield(L, -2, "z");
    luaL_setmetatable(L, kV3Mt);
}
void pushV3(lua_State* L, const Vector3& v) { pushV3(L, v.x, v.y, v.z); }

Vector3 toV3(lua_State* L, int idx) {
    Vector3 v;
    if (lua_isnoneornil(L, idx)) return v;
    if (!lua_istable(L, idx)) luaL_argerror(L, idx, "a v3 {x, y, z}");
    lua_getfield(L, idx, "x");
    v.x = float(lua_tonumber(L, -1));
    lua_getfield(L, idx, "y");
    v.y = float(lua_tonumber(L, -1));
    lua_getfield(L, idx, "z");
    v.z = float(lua_tonumber(L, -1));
    lua_pop(L, 3);
    return v;
}

lua_Integer toInt(lua_State* L, int idx) {
    if (lua_type(L, idx) == LUA_TBOOLEAN) return lua_toboolean(L, idx);
    int isnum = 0;
    const lua_Integer i = lua_tointegerx(L, idx, &isnum);
    return isnum ? i : lua_Integer(lua_tonumber(L, idx));
}

// A model: a name from the lists ("sandking_4dr"), "0x..." or the 64-bit key itself.
uint64_t modelArg(lua_State* L, int idx) {
    if (lua_type(L, idx) == LUA_TSTRING) {
        const char* s = lua_tostring(L, idx);
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) return strtoull(s + 2, nullptr, 16);
        return util::modelKey(s);
    }
    return uint64_t(luaL_checkinteger(L, idx));
}

// ---- natives -----------------------------------------------------------------------------------------------
// Upvalues: id, argument letters, return letters, name, confidence. See tools/gen_lua_natives.py for the letters
// ("c4" returns 4 raw cells as a table).
int nativeThunk(lua_State* L) {
    const uint64_t id = uint64_t(lua_tointeger(L, lua_upvalueindex(1)));
    const char* args = lua_tostring(L, lua_upvalueindex(2));
    const char* ret = lua_tostring(L, lua_upvalueindex(3));
    const char* name = lua_tostring(L, lua_upvalueindex(4));
    if (!game::nativeOk(id)) return luaL_error(L, "%s isn't in this game build", name);
    uint64_t cells[64];
    int n = 0, arg = 1;
    for (const char* a = args; *a; ++a, ++arg) {
        if (n > 60) return luaL_error(L, "%s: too many arguments", name);
        uint64_t c = 0;
        switch (*a) {
        case 'E': {
            const Entity e = toEntity(L, arg);
            cells[n++] = e.a;
            cells[n++] = e.b;
            continue;
        }
        case 'V': {
            const Vector3 v = toV3(L, arg);
            memcpy(&cells[n], &v, sizeof(v));
            n += 2;
            continue;
        }
        case 'i': { const int32_t v = int32_t(toInt(L, arg)); memcpy(&c, &v, 4); break; }
        case 'u': {
            const uint32_t v = lua_type(L, arg) == LUA_TSTRING ? util::joaat(lua_tostring(L, arg)) : uint32_t(toInt(L, arg));
            memcpy(&c, &v, 4);
            break;
        }
        case 'b': c = lua_type(L, arg) == LUA_TBOOLEAN ? lua_toboolean(L, arg) : (toInt(L, arg) != 0); break;
        case 'f': { const float v = float(lua_tonumber(L, arg)); memcpy(&c, &v, 4); break; }
        case 'a':
            // A string goes as a pointer to its bytes (names, labels): it stays on the stack for the call.
            if (lua_type(L, arg) == LUA_TSTRING) c = uint64_t(reinterpret_cast<uintptr_t>(lua_tostring(L, arg)));
            else c = uint64_t(toInt(L, arg));
            break;
        default: return luaL_error(L, "%s: bad signature", name);
        }
        cells[n++] = c;
    }
    nativeInit(id);
    for (int k = 0; k < n; ++k) nativePush64(cells[k]);
    uint64_t* r = nullptr;
    if (!safeNativeCall(&r) || !r) return luaL_error(L, "%s crashed (wrong arguments for this game?)", name);
    switch (*ret) {
    case 'v': return 0;
    case 'E': { Entity e; memcpy(&e, r, sizeof(e)); pushEntity(L, e); return 1; }
    case 'V': { Vector3 v; memcpy(&v, r, sizeof(v)); pushV3(L, v); return 1; }
    case 'i': { int32_t v; memcpy(&v, r, 4); lua_pushinteger(L, v); return 1; }
    case 'u': { uint32_t v; memcpy(&v, r, 4); lua_pushinteger(L, v); return 1; }
    case 'b': lua_pushboolean(L, (r[0] & 0xFF) != 0); return 1;
    case 'f': { float v; memcpy(&v, r, 4); lua_pushnumber(L, v); return 1; }
    case 'c': {  // several raw cells: a table of integers
        const int k = std::clamp(atoi(ret + 1), 1, 16);
        lua_createtable(L, k, 0);
        for (int j = 0; j < k; ++j) {
            lua_pushinteger(L, lua_Integer(r[j]));
            lua_rawseti(L, -2, j + 1);
        }
        return 1;
    }
    default: lua_pushinteger(L, lua_Integer(r[0])); return 1;
    }
}

void pushNative(lua_State* L, lua_Integer id, const char* args, const char* ret, const char* name, const char* conf) {
    lua_pushinteger(L, id);
    lua_pushstring(L, args);
    lua_pushstring(L, ret);
    lua_pushstring(L, name);
    lua_pushstring(L, conf);
    lua_pushcclosure(L, nativeThunk, 5);
}

bool retOk(const char* ret) {
    if (ret[0] == 'c') {
        const int k = atoi(ret + 1);
        return k >= 1 && k <= 16;
    }
    return strchr("vEVuibfa", ret[0]) && !ret[1];
}

// N(NAMESPACE, "NAME", id, "args", "ret", "confidence"): one line of natives.lua.
int k_bindInto(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    const char* name = luaL_checkstring(L, 2);
    pushNative(L, luaL_checkinteger(L, 3), luaL_checkstring(L, 4), luaL_checkstring(L, 5), name, luaL_optstring(L, 6, ""));
    lua_setfield(L, 1, name);
    return 0;
}

// util.native(id, "args", "ret"): a native that natives.lua doesn't have.
int u_native(lua_State* L) {
    const lua_Integer id = luaL_checkinteger(L, 1);
    const char* args = luaL_optstring(L, 2, "");
    const char* ret = luaL_optstring(L, 3, "v");
    for (const char* a = args; *a; ++a)
        if (!strchr("EVuibfa", *a)) return luaL_argerror(L, 2, "letters E V i u b f a");
    if (!retOk(ret)) return luaL_argerror(L, 3, "one of v E V i u b f a, or c1 to c16");
    pushNative(L, id, args, ret, util::fmt("native 0x%016llX", (unsigned long long)id).c_str(), "custom");
    return 1;
}

// util.native_info(fn): {name, id, args, ret, confidence, present} of a native function, or nil.
int u_nativeInfo(lua_State* L) {
    if (!lua_iscfunction(L, 1) || lua_tocfunction(L, 1) != nativeThunk) return 0;
    lua_createtable(L, 0, 6);
    static const char* const keys[] = {"id", "args", "ret", "name", "confidence"};
    for (int k = 0; k < 5; ++k) {
        lua_getupvalue(L, 1, k + 1);
        lua_setfield(L, -2, keys[k]);
    }
    lua_getupvalue(L, 1, 1);
    lua_pushboolean(L, game::nativeOk(uint64_t(lua_tointeger(L, -1))));
    lua_remove(L, -2);
    lua_setfield(L, -2, "present");
    return 1;
}

int u_requireNatives(lua_State* L) {
    Script* s = S(L);
    if (s->nativesLoaded) return 0;
    std::string code;
    if (!readAll(util::dataDir() + L"lua\\natives.lua", &code)) return luaL_error(L, "splitpath-kerosene\\lua\\natives.lua is missing");
    if (luaL_loadbuffer(L, code.data(), code.size(), "@natives.lua") != LUA_OK) return lua_error(L);
    lua_pushcfunction(L, k_bindInto);
    lua_call(L, 1, 0);
    s->nativesLoaded = true;
    return 0;
}

// ---- threads -----------------------------------------------------------------------------------------------
void runaway(lua_State* L, lua_Debug*) {
    if (util::now() - g_resumeAt > kRunawaySeconds) luaL_error(L, "ran %d s without util.yield(), so it was stopped", int(kRunawaySeconds));
}

// The function and its nargs arguments on top of L's stack become a coroutine, run from the next tick.
bool spawnThread(Script& s, lua_State* L, int nargs, bool isMain = false) {
    if (s.threads.size() >= kMaxThreads) {
        lua_pop(L, nargs + 1);
        return false;
    }
    lua_State* th = lua_newthread(L);
    if (!lua_checkstack(th, nargs + 1)) {
        lua_pop(L, nargs + 2);
        return false;
    }
    const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_sethook(th, runaway, LUA_MASKCOUNT, 20000);
    lua_xmove(L, th, nargs + 1);
    Thread t;
    t.th = th;
    t.ref = ref;
    t.wakeAt = 0;
    t.nargs = nargs;
    t.main = isMain;
    s.threads.push_back(t);
    return true;
}

void scriptError(Script& s, lua_State* th, const char* where) {
    const char* msg = lua_tostring(th, -1);
    luaL_traceback(s.L, th, msg ? msg : "(error object is not a string)", 0);
    const std::string full = lua_tostring(s.L, -1) ? lua_tostring(s.L, -1) : "?";
    lua_pop(s.L, 1);
    s.lastError = util::utf8Prefix(msg ? msg : "error", 200);
    util::log("lua %s: error in %s: %s", s.name.c_str(), where, full.c_str());
    util::toast("Lua %s: %s", s.name.c_str(), s.lastError.c_str());
    g_listDirty = true;
}

// Calls a stored Lua function as a new coroutine (a menu callback), with what push() puts on the stack.
template <class F> void callback(Script* s, int gen, int fn, F&& push) {
    if (!s->running || s->gen != gen || fn == LUA_NOREF) return;
    lua_rawgeti(s->L, LUA_REGISTRYINDEX, fn);
    const int top = lua_gettop(s->L);
    push(s->L);
    spawnThread(*s, s->L, lua_gettop(s->L) - top);
}
void callback0(Script* s, int gen, int fn) { callback(s, gen, fn, [](lua_State*) {}); }

// ---- events ---------------------------------------------------------------------------------------------------
int u_onEvent(lua_State* L) {
    static const char* const names[] = {"vehicle_entered", "vehicle_exited", "player_died", "player_respawned",
                                        "wanted_level_changed", "waypoint_set", "waypoint_removed", "script_started", "script_stopped"};
    static_assert(std::size(names) == size_t(Event::Count));
    size_t len;
    const char* name = luaL_checklstring(L, 1, &len);
    size_t k = 0;
    while (k < std::size(names) && std::string_view(name, len) != names[k]) ++k;
    if (k == std::size(names)) return luaL_argerror(L, 1, "unknown event");
    luaL_checktype(L, 2, LUA_TFUNCTION);
    Script& s = *S(L);
    if (s.handlers.size() >= kMaxHandlers) return luaL_error(L, "too many event handlers");
    lua_pushvalue(L, 2);
    s.handlers.push_back({Event(k), s.nextHandler++, luaL_ref(L, LUA_REGISTRYINDEX)});
    lua_pushinteger(L, s.handlers.back().id);
    return 1;
}
int u_removeEvent(lua_State* L) {
    const lua_Integer id = luaL_checkinteger(L, 1);
    auto& handlers = S(L)->handlers;
    const auto it = std::find_if(handlers.begin(), handlers.end(), [id](const Handler& h) { return h.id == id; });
    const bool found = it != handlers.end();
    if (found) {
        luaL_unref(L, LUA_REGISTRYINDEX, it->fn);
        handlers.erase(it);
    }
    lua_pushboolean(L, found);
    return 1;
}

template <class F> void emitEvent(Event event, F push, Script* except = nullptr) {
    for (auto& s : g_scripts) {
        if (s.get() == except || !s->running || s->stopAsked) continue;
        for (const Handler& h : s->handlers)
            if (h.event == event) callback(s.get(), s->gen, h.fn, push);
    }
}
void scriptEvent(Script& s, Event event) {
    emitEvent(event, [&s](lua_State* L) { lua_pushstring(L, s.name.c_str()); }, &s);
}

// Each group gets a fresh baseline after a gap with no listeners. Queue all callbacks before resuming any Lua.
void pollEvents() {
    bool watch[size_t(Event::Count)] = {};
    for (auto& s : g_scripts)
        if (s->running && !s->stopAsked)
            for (const Handler& h : s->handlers) watch[size_t(h.event)] = true;
    const auto wants = [&](Event e) { return watch[size_t(e)]; };
    const auto none = [](lua_State*) {};
    static bool haveCar = false, haveLife = false, haveWanted = false, havePoint = false;
    static Vehicle car;
    static bool dead = false, active = false;
    static int wanted = 0;
    static engine::Vec3 point;
    if (wants(Event::Enter) || wants(Event::Exit)) {
        const Vehicle now = game::vehicle();
        if (haveCar && now != car) {
            if (car.valid()) emitEvent(Event::Exit, [](lua_State* L) { pushEntity(L, car); });
            if (now.valid()) emitEvent(Event::Enter, [now](lua_State* L) { pushEntity(L, now); });
        }
        car = now;
        haveCar = true;
    } else haveCar = false;
    if (wants(Event::Died) || wants(Event::Respawned)) {
        const Ped ped = game::me();
        if (ped.valid()) {  // a missing ped during respawn isn't alive yet
            const bool now = engine::entity::isDead(toHandle(ped));
            if (haveLife && dead != now) emitEvent(now ? Event::Died : Event::Respawned, none);
            dead = now;
            haveLife = true;
        }
    } else haveLife = false;
    if (wants(Event::Wanted)) {
        const int now = engine::world::wantedLevel();
        if (haveWanted && wanted != now) emitEvent(Event::Wanted, [now](lua_State* L) {
            lua_pushinteger(L, now);
            lua_pushinteger(L, wanted);
        });
        wanted = now;
        haveWanted = true;
    } else haveWanted = false;
    if (wants(Event::Set) || wants(Event::Removed)) {
        engine::Vec3 pos;
        const bool now = engine::world::waypoint(&pos);
        if (havePoint) {
            // Z may settle after the map loads. Only a new pin or a move in the map plane counts.
            if (now && (!active || pos.x != point.x || pos.y != point.y))
                emitEvent(Event::Set, [pos](lua_State* L) { pushV3(L, pos.x, pos.y, pos.z); });
            if (!now && active) emitEvent(Event::Removed, none);
        }
        point = pos;
        active = now;
        havePoint = true;
    } else havePoint = false;
}

int u_createThread(lua_State* L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    const int nargs = lua_gettop(L) - 1;
    if (!spawnThread(*S(L), L, nargs)) return luaL_error(L, "too many threads (%d)", int(kMaxThreads));
    return 0;
}

// ---- jobs: spawning waits for the game, so it runs on the worker fiber --------------------------------------
int postJob(lua_State* L, const char* label, std::function<bool(Entity*)> work) {
    Script* s = S(L);
    const int id = g_nextJob++;
    const int gen = s->gen;
    g_jobs[id] = JobResult{};
    const bool queued = jobs::post(label, [id, s, gen, work] {
        Entity e;
        const bool ok = s->running && s->gen == gen && work(&e);
        if (ok && (!s->running || s->gen != gen)) {  // the script stopped while it waited: nobody wants it
            game::deleteEntity(e);
            g_jobs.erase(id);
            return;
        }
        JobResult& r = g_jobs[id];
        r.done = true;
        r.ok = ok;
        r.e = e;
    });
    if (!queued) {
        g_jobs.erase(id);
        lua_pushnil(L);
        return 1;
    }
    lua_pushinteger(L, id);
    return 1;
}

// _K.job(id): nil while it runs, then ok, entity (and forgets it).
int k_job(lua_State* L) {
    const int id = int(luaL_checkinteger(L, 1));
    auto it = g_jobs.find(id);
    if (it == g_jobs.end()) {
        lua_pushboolean(L, 0);
        return 1;
    }
    if (!it->second.done) return 0;
    lua_pushboolean(L, it->second.ok);
    pushEntity(L, it->second.e);
    g_jobs.erase(it);
    return 2;
}

int k_spawnPed(lua_State* L) {
    const uint64_t key = modelArg(L, 1);
    const Vector3 at = toV3(L, 2);
    const float heading = float(luaL_optnumber(L, 3, 0));
    return postJob(L, "Lua: spawn ped", [key, at, heading](Entity* out) {
        if (!game::loadModel(key, 6000)) return false;
        const bool ok = game::createPed(key, at, heading, out);
        game::releaseModel(key);
        return ok;
    });
}
int k_spawnVehicle(lua_State* L) {
    const uint64_t key = modelArg(L, 1);
    const Vector3 at = toV3(L, 2);
    const float heading = float(luaL_optnumber(L, 3, 0));
    return postJob(L, "Lua: spawn vehicle", [key, at, heading](Entity* out) {
        if (!game::loadModel(key, 6000)) return false;
        const bool ok = game::createVehicle(key, at, heading, out);
        game::releaseModel(key);
        return ok;
    });
}
int k_armPed(lua_State* L) {
    const Entity p = toEntity(L, 1);
    // A kit by name, or one weapon by its hash (API 5).
    const bool exact = lua_type(L, 2) == LUA_TNUMBER;
    const uint32_t hash = exact ? uint32_t(lua_tointeger(L, 2)) : 0;
    const std::string kit = exact ? std::string() : luaL_optstring(L, 2, "Random Gun");
    return postJob(L, "Lua: arm ped", [p, kit, exact, hash](Entity* out) {
        if (!game::exists(p)) return false;
        weapons::armNpc(p, exact ? std::vector<uint32_t>{hash} : weapons::npcKit(kit));
        *out = Entity{};  // nothing to hand back (and nothing to delete)
        return true;
    });
}

// ---- util --------------------------------------------------------------------------------------------------
std::string joinArgs(lua_State* L) {
    std::string out;
    const int n = lua_gettop(L);
    for (int i = 1; i <= n; ++i) {
        if (i > 1) out += "\t";
        out += luaL_tolstring(L, i, nullptr);
        lua_pop(L, 1);
    }
    return out;
}
int u_toast(lua_State* L) {
    util::toast("%s", util::utf8Prefix(joinArgs(L), 300).c_str());
    return 0;
}
int u_log(lua_State* L) {
    util::log("lua %s: %s", S(L)->name.c_str(), joinArgs(L).c_str());
    return 0;
}
int u_joaat(lua_State* L) {
    lua_pushinteger(L, util::joaat(luaL_checkstring(L, 1)));
    return 1;
}
int u_modelKey(lua_State* L) {
    lua_pushinteger(L, lua_Integer(modelArg(L, 1)));
    return 1;
}
int u_millis(lua_State* L) {
    lua_pushinteger(L, lua_Integer(util::now() * 1000.0));
    return 1;
}
int u_seconds(lua_State* L) {
    lua_pushnumber(L, util::now());
    return 1;
}
int u_onStop(lua_State* L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    lua_pushvalue(L, 1);
    S(L)->stopFns.push_back(luaL_ref(L, LUA_REGISTRYINDEX));
    return 0;
}
int u_stopScript(lua_State* L) {
    S(L)->stopAsked = true;
    return 0;
}
int u_groundZ(lua_State* L) {
    float z = 0;
    if (!game::groundZ(toV3(L, 1), &z)) return 0;
    lua_pushnumber(L, z);
    return 1;
}
// util.models("peds" | "vehicles"): Kerosene's model lists, {name, category, key, state} each (state 1: the game
// takes it, -1: it doesn't, 0: not checked yet).
int u_models(lua_State* L) {
    const char* kind = luaL_optstring(L, 1, "peds");
    const std::vector<models::Model>& all = models::list(strcmp(kind, "vehicles") == 0 ? models::VEHICLES : models::PEDS);
    lua_createtable(L, int(all.size()), 0);
    for (size_t i = 0; i < all.size(); ++i) {
        lua_createtable(L, 0, 4);
        lua_pushstring(L, all[i].name.c_str());
        lua_setfield(L, -2, "name");
        lua_pushstring(L, all[i].category.c_str());
        lua_setfield(L, -2, "category");
        lua_pushinteger(L, lua_Integer(all[i].key));
        lua_setfield(L, -2, "key");
        lua_pushinteger(L, all[i].state);
        lua_setfield(L, -2, "state");
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    return 1;
}
int u_isPedModel(lua_State* L) {
    lua_pushboolean(L, game::modelIsPed(modelArg(L, 1)));
    return 1;
}
int u_isVehicleModel(lua_State* L) {
    lua_pushboolean(L, game::modelIsVehicle(modelArg(L, 1)));
    return 1;
}
int u_waypoint(lua_State* L) {
    engine::Vec3 w;
    if (!engine::world::waypoint(&w)) return 0;
    pushV3(L, w.x, w.y, w.z);
    return 1;
}
int u_scriptName(lua_State* L) {
    lua_pushstring(L, S(L)->name.c_str());
    return 1;
}

// ---- players and entities ------------------------------------------------------------------------------------
int p_user(lua_State* L) {
    lua_pushinteger(L, game::player());
    return 1;
}
int p_userPed(lua_State* L) {
    pushEntity(L, game::me());
    return 1;
}
int e_userVehicle(lua_State* L) {
    pushEntity(L, game::vehicle());
    return 1;
}
int e_exists(lua_State* L) {
    lua_pushboolean(L, game::exists(toEntity(L, 1)));
    return 1;
}
int e_isPed(lua_State* L) {
    const Entity e = toEntity(L, 1);
    lua_pushboolean(L, game::exists(e) && game::isPed(e));
    return 1;
}
int e_position(lua_State* L) {
    const Entity e = toEntity(L, 1);
    if (!game::exists(e)) return 0;
    pushV3(L, game::coords(e));
    return 1;
}
int e_heading(lua_State* L) {
    const Entity e = toEntity(L, 1);
    if (!game::exists(e)) return 0;
    lua_pushnumber(L, game::heading(e));
    return 1;
}
int e_offset(lua_State* L) {
    const Entity e = toEntity(L, 1);
    if (!game::exists(e)) return 0;
    pushV3(L, game::offset(e, float(luaL_optnumber(L, 2, 0)), float(luaL_optnumber(L, 3, 0)), float(luaL_optnumber(L, 4, 0))));
    return 1;
}
int e_model(lua_State* L) {
    const Entity e = toEntity(L, 1);
    if (!game::exists(e)) return 0;
    lua_pushinteger(L, lua_Integer(game::modelOf(e)));
    return 1;
}
int e_delete(lua_State* L) {
    Entity e = toEntity(L, 1);
    lua_pushboolean(L, e.valid() && game::deleteEntity(e));
    return 1;
}
void pushList(lua_State* L, const std::vector<Entity>& v) {
    lua_createtable(L, int(v.size()), 0);
    for (size_t i = 0; i < v.size(); ++i) {
        pushEntity(L, v[i]);
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
}
int e_nearbyVehicles(lua_State* L) {
    pushList(L, game::nearbyVehicles(float(luaL_optnumber(L, 1, 150)), int(luaL_optinteger(L, 2, 64))));
    return 1;
}
int e_nearbyPeds(lua_State* L) {
    pushList(L, game::nearbyPeds(float(luaL_optnumber(L, 1, 150)), int(luaL_optinteger(L, 2, 64))));
    return 1;
}
// Hands an entity back to the game, which removes it once you're far away (the native wants a pointer to it).
int e_noLongerNeeded(lua_State* L) {
    Entity e = toEntity(L, 1);
    if (game::exists(e)) ENTITY::SET_ENTITY_AS_NO_LONGER_NEEDED(reinterpret_cast<Any>(&e));
    return 0;
}
int e_teleport(lua_State* L) {
    const Entity e = toEntity(L, 1);
    if (game::exists(e)) game::teleport(e, toV3(L, 2));
    return 0;
}

// ---- memory: buffers for natives that write their answer to a pointer ------------------------------------------
int m_alloc(lua_State* L) {
    Script* s = S(L);
    const lua_Integer size = luaL_optinteger(L, 1, 16);
    if (size <= 0 || size > (1 << 20)) return luaL_argerror(L, 1, "1 to 1048576 bytes");
    if (s->blocks.size() >= kMaxBlocks) return luaL_error(L, "too many memory blocks: free some");
    void* p = calloc(1, size_t(size) + 16);  // a little slack: natives often write a whole cell
    if (!p) return luaL_error(L, "out of memory");
    s->blocks.push_back(p);
    lua_pushinteger(L, lua_Integer(reinterpret_cast<uintptr_t>(p)));
    return 1;
}
int m_free(lua_State* L) {
    Script* s = S(L);
    void* p = reinterpret_cast<void*>(uintptr_t(luaL_checkinteger(L, 1)));
    auto it = std::find(s->blocks.begin(), s->blocks.end(), p);
    if (it == s->blocks.end()) return luaL_argerror(L, 1, "not a block from memory.alloc");
    free(p);
    s->blocks.erase(it);
    return 0;
}
void* addrArg(lua_State* L) {
    const lua_Integer a = luaL_checkinteger(L, 1) + luaL_optinteger(L, 2, 0);
    if (!a) luaL_argerror(L, 1, "null address");
    return reinterpret_cast<void*>(uintptr_t(a));
}
template <class T> T readAt(lua_State* L) {
    T v{};
    if (!safeCopy(&v, addrArg(L), sizeof(T))) luaL_error(L, "can't read that address");
    return v;
}
template <class T> void writeAt(lua_State* L, const T& v) {
    if (!safeCopy(addrArg(L), &v, sizeof(T))) luaL_error(L, "can't write that address");
}
// read_*(addr [, offset]); write_*(addr, offset, value)
int m_readByte(lua_State* L) { lua_pushinteger(L, readAt<uint8_t>(L)); return 1; }
int m_readInt(lua_State* L) { lua_pushinteger(L, readAt<int32_t>(L)); return 1; }
int m_readLong(lua_State* L) { lua_pushinteger(L, readAt<int64_t>(L)); return 1; }
int m_readFloat(lua_State* L) { lua_pushnumber(L, readAt<float>(L)); return 1; }
int m_readEntity(lua_State* L) { pushEntity(L, readAt<Entity>(L)); return 1; }
int m_readV3(lua_State* L) { pushV3(L, readAt<Vector3>(L)); return 1; }
int m_writeByte(lua_State* L) { writeAt<uint8_t>(L, uint8_t(luaL_checkinteger(L, 3))); return 0; }
int m_writeInt(lua_State* L) { writeAt<int32_t>(L, int32_t(luaL_checkinteger(L, 3))); return 0; }
int m_writeLong(lua_State* L) { writeAt<int64_t>(L, int64_t(luaL_checkinteger(L, 3))); return 0; }
int m_writeFloat(lua_State* L) { writeAt<float>(L, float(luaL_checknumber(L, 3))); return 0; }
int m_writeV3(lua_State* L) { writeAt<Vector3>(L, toV3(L, 3)); return 0; }
int m_allocInt(lua_State* L) {
    lua_settop(L, 0);
    lua_pushinteger(L, 8);
    return m_alloc(L);
}
// read_string(addr [, offset]): the text up to its NUL (at most 64 KiB).
int m_readString(lua_State* L) {
    const char* p = static_cast<const char*>(addrArg(L));
    std::string out;
    char c = 0;
    while (out.size() < 65536) {
        if (!safeCopy(&c, p + out.size(), 1)) return luaL_error(L, "can't read that address");
        if (!c) break;
        out += c;
    }
    lua_pushlstring(L, out.data(), out.size());
    return 1;
}
// write_string(addr, offset, text): the text and a NUL.
int m_writeString(lua_State* L) {
    size_t n = 0;
    const char* t = luaL_checklstring(L, 3, &n);
    if (!safeCopy(addrArg(L), t, n + 1)) return luaL_error(L, "can't write that address");
    return 0;
}

// ---- entities: helpers over natives that splitpath-kerosene's own features use (so they're checked in game) ---------
int e_isVehicle(lua_State* L) {
    const Entity e = toEntity(L, 1);
    lua_pushboolean(L, game::exists(e) && !game::isPed(e) && game::modelIsVehicle(game::modelOf(e)));
    return 1;
}
int e_speed(lua_State* L) {
    const Entity e = toEntity(L, 1);
    if (!game::exists(e)) return 0;
    lua_pushnumber(L, ENTITY::GET_ENTITY_SPEED(e));
    return 1;
}
int e_velocity(lua_State* L) {
    const Entity e = toEntity(L, 1);
    if (!game::exists(e)) return 0;
    pushV3(L, vh::invoke<Vector3>(0x95BE623A0D24F67Eull, e, FALSE));  // GET_ENTITY_SPEED_VECTOR, world space
    return 1;
}
int e_setVelocity(lua_State* L) {
    const Entity e = toEntity(L, 1);
    if (game::exists(e)) ENTITY::SET_ENTITY_VELOCITY(e, toV3(L, 2));
    return 0;
}
int e_setHeading(lua_State* L) {
    const Entity e = toEntity(L, 1);
    if (game::exists(e)) ENTITY::SET_ENTITY_HEADING(e, float(luaL_checknumber(L, 2)));
    return 0;
}
int e_health(lua_State* L) {
    const Entity e = toEntity(L, 1);
    if (!game::exists(e)) return 0;
    lua_pushinteger(L, ENTITY::GET_ENTITY_HEALTH(e));
    return 1;
}
int e_setHealth(lua_State* L) {
    const Entity e = toEntity(L, 1);
    if (game::exists(e)) ENTITY::SET_ENTITY_HEALTH(e, int(luaL_checkinteger(L, 2)), Entity{}, FALSE, FALSE);
    return 0;
}
int e_freeze(lua_State* L) {
    const Entity e = toEntity(L, 1);
    if (game::exists(e)) ENTITY::FREEZE_ENTITY_POSITION(e, lua_toboolean(L, 2) ? TRUE : FALSE);
    return 0;
}
int e_setInvincible(lua_State* L) {
    const Entity e = toEntity(L, 1);
    if (game::exists(e)) ENTITY::SET_ENTITY_INVINCIBLE(e, lua_toboolean(L, 2) ? TRUE : FALSE);
    return 0;
}
// apply_force(e, force [, type]): an impulse through the centre of mass (type 1, as Increased Mass uses).
int e_applyForce(lua_State* L) {
    const Entity e = toEntity(L, 1);
    if (game::exists(e))
        ENTITY::APPLY_FORCE_TO_ENTITY(e, int(luaL_optinteger(L, 3, 1)), toV3(L, 2), game::vec(0, 0, 0), 0, FALSE, TRUE, TRUE, FALSE, TRUE);
    return 0;
}

// ---- keys: what ViceHook reports to plugins (works while the menu blocks the game's input) ---------------------
// A key by name ("F5", "K", "NUM4", "PAGEDOWN"...), case ignored; 0 if unknown.
int keyByName(std::string k) {
    for (char& c : k) c = char(toupper(static_cast<unsigned char>(c)));
    k.erase(std::remove(k.begin(), k.end(), ' '), k.end());
    if (k.size() == 1 && (isalnum(static_cast<unsigned char>(k[0])))) return k[0];
    if (k.size() >= 2 && k.size() <= 3 && k[0] == 'F' && isdigit(static_cast<unsigned char>(k[1]))) {
        const int n = atoi(k.c_str() + 1);
        if (n >= 1 && n <= 24) return VK_F1 + n - 1;
    }
    if (k.size() == 4 && k.compare(0, 3, "NUM") == 0 && isdigit(static_cast<unsigned char>(k[3]))) return VK_NUMPAD0 + (k[3] - '0');
    static const std::pair<const char*, int> names[] = {
        {"SHIFT", VK_SHIFT}, {"CTRL", VK_CONTROL}, {"CONTROL", VK_CONTROL}, {"ALT", VK_MENU}, {"SPACE", VK_SPACE},
        {"ENTER", VK_RETURN}, {"RETURN", VK_RETURN}, {"ESC", VK_ESCAPE}, {"ESCAPE", VK_ESCAPE}, {"TAB", VK_TAB},
        {"BACKSPACE", VK_BACK}, {"UP", VK_UP}, {"DOWN", VK_DOWN}, {"LEFT", VK_LEFT}, {"RIGHT", VK_RIGHT},
        {"INSERT", VK_INSERT}, {"DELETE", VK_DELETE}, {"HOME", VK_HOME}, {"END", VK_END}, {"PAGEUP", VK_PRIOR},
        {"PAGEDOWN", VK_NEXT}, {"LBUTTON", VK_LBUTTON}, {"RBUTTON", VK_RBUTTON}, {"MBUTTON", VK_MBUTTON}};
    for (const auto& n : names)
        if (k == n.first) return n.second;
    if (k.size() > 2 && k[0] == '0' && k[1] == 'X') {
        const long vk = strtol(k.c_str(), nullptr, 16);
        if (vk > 0 && vk < 256) return int(vk);
    }
    return 0;
}
int keyArg(lua_State* L, int idx) {
    if (lua_type(L, idx) == LUA_TNUMBER) return int(lua_tointeger(L, idx));
    const int vk = keyByName(luaL_checkstring(L, idx));
    if (!vk) return luaL_argerror(L, idx, "a virtual-key code, a letter or digit, F1-F24, NUM0-NUM9 or a key name");
    return vk;
}
bool isMouse(int vk) { return vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON; }

// A hotkey: a key code, or a name with modifiers in front ("Ctrl+Shift+F5").
Combo comboArg(lua_State* L, int idx) {
    Combo c;
    if (lua_type(L, idx) == LUA_TNUMBER) {
        c.vk = int(lua_tointeger(L, idx));
    } else {
        std::string s = luaL_checkstring(L, idx);
        size_t at = 0;
        for (size_t plus; (plus = s.find('+', at)) != std::string::npos && plus + 1 < s.size(); at = plus + 1) {
            std::string m = util::trim(s.substr(at, plus - at));
            for (char& ch : m) ch = char(toupper(static_cast<unsigned char>(ch)));
            if (m == "CTRL" || m == "CONTROL") c.mods |= kModCtrl;
            else if (m == "SHIFT") c.mods |= kModShift;
            else if (m == "ALT") c.mods |= kModAlt;
            else luaL_argerror(L, idx, "modifiers are Ctrl, Shift and Alt (\"Ctrl+F5\")");
        }
        c.vk = keyByName(util::trim(s.substr(at)));
    }
    if (c.vk <= 0 || c.vk >= 256) luaL_argerror(L, idx, "a key: F5, Ctrl+F5, K, NUM4, PAGEDOWN or a key code");
    if (isMouse(c.vk)) luaL_argerror(L, idx, "mouse buttons can't be hotkeys");
    return c;
}
std::string keyLabel(int vk) {
    const std::string n = ui::keyName(vk);
    if (!n.empty()) return n;
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) return std::string(1, char(vk));
    if (vk >= VK_F1 && vk <= VK_F24) return "F" + std::to_string(vk - VK_F1 + 1);
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return "Num " + std::to_string(vk - VK_NUMPAD0);
    switch (vk) {
    case VK_SHIFT: return "Shift";
    case VK_CONTROL: return "Ctrl";
    case VK_MENU: return "Alt";
    case VK_SPACE: return "Space";
    case VK_RETURN: return "Enter";
    case VK_ESCAPE: return "Esc";
    case VK_TAB: return "Tab";
    case VK_BACK: return "Backspace";
    case VK_INSERT: return "Insert";
    case VK_UP: return "Up";
    case VK_DOWN: return "Down";
    case VK_LEFT: return "Left";
    case VK_RIGHT: return "Right";
    default: return util::fmt("0x%02X", vk);
    }
}
std::string comboLabel(const Combo& c) {
    std::string s;
    if (c.mods & kModCtrl) s += "Ctrl+";
    if (c.mods & kModShift) s += "Shift+";
    if (c.mods & kModAlt) s += "Alt+";
    return s + keyLabel(c.vk);
}
// Went down this frame, with exactly its modifiers held (a modifier that is the key itself doesn't count).
bool comboPressed(const Combo& c) {
    if (c.vk <= 0 || !ui::keyPressed(c.vk)) return false;
    // The keyboard handler may report either the generic key or its left / right one.
    const auto held = [&](int vk, int left, int right, uint8_t bit) {
        if (c.vk == vk || c.vk == left || c.vk == right) return true;
        return (ui::keyDown(vk) || ui::keyDown(left) || ui::keyDown(right)) == ((c.mods & bit) != 0);
    };
    return held(VK_CONTROL, 0xA2, 0xA3, kModCtrl) && held(VK_SHIFT, 0xA0, 0xA1, kModShift) && held(VK_MENU, 0xA4, 0xA5, kModAlt);
}
int u_keyDown(lua_State* L) {
    const int vk = keyArg(L, 1);
#ifdef _WIN32
    if (isMouse(vk)) return lua_pushboolean(L, (GetAsyncKeyState(vk) & 0x8000) != 0), 1;
#endif
    lua_pushboolean(L, ui::keyDown(vk));
    return 1;
}
int u_keyPressed(lua_State* L) {
    lua_pushboolean(L, ui::keyPressed(keyArg(L, 1)));
    return 1;
}

// ---- directx: drawing on screen, in screen fractions (0..1). Call it every frame you want it shown --------------
uint32_t colourArg(lua_State* L, int idx, uint32_t def) {
    if (lua_isnoneornil(L, idx)) return def;
    if (lua_type(L, idx) == LUA_TNUMBER) return uint32_t(lua_tointeger(L, idx));
    luaL_checktype(L, idx, LUA_TTABLE);
    auto ch = [&](const char* key, int pos, float d) {
        lua_getfield(L, idx, key);
        if (lua_isnil(L, -1)) {
            lua_pop(L, 1);
            lua_rawgeti(L, idx, pos);
        }
        const float v = lua_isnumber(L, -1) ? float(lua_tonumber(L, -1)) : d;
        lua_pop(L, 1);
        return uint32_t(std::clamp(v, 0.f, 1.f) * 255.f + 0.5f);
    };
    return ch("r", 1, 1) << 24 | ch("g", 2, 1) << 16 | ch("b", 3, 1) << 8 | ch("a", 4, 1);
}
// draw_text(x, y, text [, align [, scale [, colour]]]): align 0 left, 1 centre, 2 right; scale 1 is the menu's text.
int dx_text(lua_State* L) {
    if (ui::hidden()) return 0;
    const float x = float(luaL_checknumber(L, 1)), y = float(luaL_checknumber(L, 2));
    const std::string t = luaL_tolstring(L, 3, nullptr);
    lua_pop(L, 1);
    const int align = std::clamp(int(luaL_optinteger(L, 4, 0)), 0, 2);
    const float scale = std::clamp(float(luaL_optnumber(L, 5, 1.0)), 0.1f, 10.f);
    ui::text(t, x, y, 0.0125f * scale, colourArg(L, 6, 0xFFFFFFFF), align);
    return 0;
}
// draw_rect(x, y, w, h [, colour])
int dx_rect(lua_State* L) {
    if (ui::hidden()) return 0;
    ui::rect(float(luaL_checknumber(L, 1)), float(luaL_checknumber(L, 2)), float(luaL_checknumber(L, 3)),
             float(luaL_checknumber(L, 4)), colourArg(L, 5, 0x000000A0));
    return 0;
}
// world_to_screen(pos): x, y in screen fractions, or nil when it's behind the camera.
int dx_worldToScreen(lua_State* L) {
    float x = 0, y = 0;
    if (!game::worldToScreen(toV3(L, 1), &x, &y)) return 0;
    lua_pushnumber(L, x);
    lua_pushnumber(L, y);
    return 2;
}
int dx_aspect(lua_State* L) {
    lua_pushnumber(L, ui::winAspect());
    return 1;
}

// ---- filesystem: only inside the splitpath-kerosene folder (unless settings.ini has lua_unrestricted=1) -----------
std::wstring baseDir() { return util::dataDir(); }
// A script's path: relative ones are inside scripts\. Raises an error for one outside the splitpath-kerosene folder.
std::wstring safePath(lua_State* L, int idx) {
    std::wstring p = util::toWide(luaL_checkstring(L, idx));
    for (wchar_t& c : p)
        if (c == L'/') c = L'\\';
    const bool absolute = (p.size() > 1 && p[1] == L':') || (!p.empty() && p[0] == L'\\');
    if (!absolute) p = scriptsDir() + p;
    wchar_t full[MAX_PATH * 2];
    const DWORD n = GetFullPathNameW(p.c_str(), DWORD(std::size(full)), full, nullptr);
    if (!n || n >= std::size(full)) luaL_error(L, "bad path");
    std::wstring f(full, n);
    if (S(L)->unrestricted) return f;
    const std::wstring base = baseDir();
    const std::wstring root = base.substr(0, base.size() - 1);  // without the trailing backslash
    if (_wcsicmp(f.c_str(), root.c_str()) != 0 && _wcsnicmp(f.c_str(), base.c_str(), base.size()) != 0)
        luaL_error(L, "%s is outside the splitpath-kerosene folder (scripts can only use files in it)", util::toUtf8(f).c_str());
    return f;
}
// ViceHook owns the images for the life of the plugin. Only hand out ids a script has opened itself.
struct Texture {
    std::wstring path;
    int id;
};
std::vector<Texture> g_textures;

int dx_createTexture(lua_State* L) {
    luaL_checktype(L, 1, LUA_TSTRING);
    const size_t len = lua_rawlen(L, 1);
    if (!len || len > MAX_PATH * 8 || len != strlen(lua_tostring(L, 1))) return luaL_argerror(L, 1, "bad texture path");
    const std::wstring path = safePath(L, 1);
    const size_t dot = path.rfind(L'.');
    const std::string ext = dot == std::wstring::npos ? "" : util::lower(util::toUtf8(path.substr(dot)));
    if (ext != ".png" && ext != ".jpg" && ext != ".jpeg" && ext != ".bmp" && ext != ".gif" && ext != ".tif" && ext != ".tiff")
        return luaL_argerror(L, 1, "expected PNG, JPEG, BMP, GIF or TIFF");
    if (!S(L)->unrestricted) {
        // A junction inside the data folder can lead outside it even after GetFullPathName.
        const size_t start = baseDir().size();
        if (path.find(L':', start) != std::wstring::npos) return luaL_argerror(L, 1, "bad texture path");
        for (size_t end = path.find(L'\\', start);; end = path.find(L'\\', end + 1)) {
            const DWORD attr = GetFileAttributesW(path.substr(0, end).c_str());
            if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_REPARSE_POINT))
                return luaL_argerror(L, 1, "missing texture or unsupported link");
            if (end == std::wstring::npos) {
                if (attr & FILE_ATTRIBUTE_DIRECTORY) return luaL_argerror(L, 1, "expected an image file");
                break;
            }
        }
    }
    int index = 0;
    while (index < int(g_textures.size()) && _wcsicmp(path.c_str(), g_textures[index].path.c_str())) ++index;
    auto& owned = S(L)->textures;
    if (std::find(owned.begin(), owned.end(), index) == owned.end()) {
        if (owned.size() >= kMaxScriptTextures) return luaL_error(L, "too many textures for this script");
        if (index == int(g_textures.size())) {
            if (g_textures.size() >= kMaxTextures) return luaL_error(L, "texture cache full");
            const int id = createTexture(util::toUtf8(path).c_str());
            if (id < 0) return luaL_error(L, "ViceHook couldn't load the texture");
            g_textures.push_back({path, id});
        }
        owned.push_back(index);
    }
    lua_pushinteger(L, index + 1);
    return 1;
}
int dx_drawTexture(lua_State* L) {
    const lua_Integer id = luaL_checkinteger(L, 1);
    const auto& owned = S(L)->textures;
    if (id < 1 || id > lua_Integer(g_textures.size()) || std::find(owned.begin(), owned.end(), int(id - 1)) == owned.end())
        return luaL_argerror(L, 1, "unknown texture id");
    const auto coord = [L](int arg) {
        const double v = luaL_checknumber(L, arg);
        if (!std::isfinite(v) || std::fabs(v) > 10000) luaL_argerror(L, arg, "invalid screen fraction");
        return float(v);
    };
    const float x = coord(2), y = coord(3), w = coord(4), h = coord(5);
    if (w <= 0) return luaL_argerror(L, 4, "width must be positive");
    const float alpha = lua_isnoneornil(L, 6) ? 1.f : std::clamp(coord(6), 0.f, 1.f);
    if (!ui::hidden()) drawImage(g_textures[size_t(id - 1)].id, x, y, w, h, alpha);
    return 0;
}

int k_safePath(lua_State* L) {
    lua_pushstring(L, util::toUtf8(safePath(L, 1)).c_str());
    return 1;
}
int fs_scriptsDir(lua_State* L) {
    lua_pushstring(L, util::toUtf8(scriptsDir()).c_str());
    return 1;
}
int fs_storeDir(lua_State* L) {
    const std::wstring d = scriptsDir() + L"store\\";
    CreateDirectoryW(d.c_str(), nullptr);
    lua_pushstring(L, util::toUtf8(d).c_str());
    return 1;
}
int fs_resourcesDir(lua_State* L) {
    const std::wstring d = scriptsDir() + L"resources\\";
    CreateDirectoryW(d.c_str(), nullptr);
    lua_pushstring(L, util::toUtf8(d).c_str());
    return 1;
}
int fs_exists(lua_State* L) {
    lua_pushboolean(L, GetFileAttributesW(safePath(L, 1).c_str()) != INVALID_FILE_ATTRIBUTES);
    return 1;
}
int fs_isDir(lua_State* L) {
    const DWORD a = GetFileAttributesW(safePath(L, 1).c_str());
    lua_pushboolean(L, a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY));
    return 1;
}
// mkdirs(path): the folder and any missing parents.
int fs_mkdirs(lua_State* L) {
    const std::wstring p = safePath(L, 1);
    for (size_t i = 3; i <= p.size(); ++i)
        if (i == p.size() || p[i] == L'\\') CreateDirectoryW(p.substr(0, i).c_str(), nullptr);
    const DWORD a = GetFileAttributesW(p.c_str());
    lua_pushboolean(L, a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY));
    return 1;
}
// list_files(dir): full paths of what's in it (files and folders), sorted.
int fs_listFiles(lua_State* L) {
    std::wstring d = safePath(L, 1);
    if (!d.empty() && d.back() != L'\\') d += L'\\';
    std::vector<std::string> names;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((d + L"*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L".."))
                names.push_back(util::toUtf8(d + fd.cFileName));
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(names.begin(), names.end());
    lua_createtable(L, int(names.size()), 0);
    for (size_t i = 0; i < names.size(); ++i) {
        lua_pushstring(L, names[i].c_str());
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    return 1;
}

// ---- sharing between scripts ---------------------------------------------------------------------------------
// Each script has its own Lua state, so what one gives another is copied: nil, booleans, numbers, strings, entities
// and tables of those (v3s stay v3s). Functions can't be copied: util.expose / util.call run one in the script that
// has it.
struct Value {
    enum Type : uint8_t { Nil, Bool, Int, Num, Str, Ent, Table } t = Nil;
    bool b = false, v3 = false;
    lua_Integer i = 0;
    double n = 0;
    std::string s;
    Entity e;
    std::vector<Value> keys, vals;
};

bool toValue(lua_State* L, int idx, Value& v, int depth, int& budget, std::string& err) {
    idx = lua_absindex(L, idx);
    if (--budget < 0) {
        err = "too big to pass between scripts";
        return false;
    }
    switch (lua_type(L, idx)) {
    case LUA_TNIL: v.t = Value::Nil; return true;
    case LUA_TBOOLEAN: v.t = Value::Bool; v.b = lua_toboolean(L, idx) != 0; return true;
    case LUA_TNUMBER:
        if (lua_isinteger(L, idx)) v.t = Value::Int, v.i = lua_tointeger(L, idx);
        else v.t = Value::Num, v.n = lua_tonumber(L, idx);
        return true;
    case LUA_TSTRING: {
        size_t len = 0;
        const char* p = lua_tolstring(L, idx, &len);
        v.t = Value::Str;
        v.s.assign(p, len);
        return true;
    }
    case LUA_TUSERDATA:
        if (auto* p = static_cast<Entity*>(luaL_testudata(L, idx, kEntityMt))) {
            v.t = Value::Ent;
            v.e = *p;
            return true;
        }
        break;
    case LUA_TTABLE: {
        if (depth >= kMaxValueDepth) {
            err = "tables nested too deep (or a table that holds itself)";
            return false;
        }
        if (!lua_checkstack(L, 4)) {
            err = "out of stack";
            return false;
        }
        v.t = Value::Table;
        if (lua_getmetatable(L, idx)) {
            luaL_getmetatable(L, kV3Mt);
            v.v3 = lua_rawequal(L, -1, -2) != 0;
            lua_pop(L, 2);
        }
        lua_pushnil(L);
        while (lua_next(L, idx)) {
            v.keys.emplace_back();
            v.vals.emplace_back();
            if (!toValue(L, -2, v.keys.back(), depth + 1, budget, err) || !toValue(L, -1, v.vals.back(), depth + 1, budget, err)) {
                lua_pop(L, 2);
                return false;
            }
            lua_pop(L, 1);
        }
        return true;
    }
    default: break;
    }
    err = std::string("can't pass a ") + luaL_typename(L, idx) + " to another script";
    return false;
}

// False when L's stack can't grow (the caller raises the error in the right state).
bool pushValue(lua_State* L, const Value& v) {
    if (!lua_checkstack(L, 4)) return false;
    switch (v.t) {
    case Value::Nil: lua_pushnil(L); break;
    case Value::Bool: lua_pushboolean(L, v.b); break;
    case Value::Int: lua_pushinteger(L, v.i); break;
    case Value::Num: lua_pushnumber(L, v.n); break;
    case Value::Str: lua_pushlstring(L, v.s.data(), v.s.size()); break;
    case Value::Ent: pushEntity(L, v.e); break;
    case Value::Table:
        lua_createtable(L, 0, int(v.keys.size()));
        for (size_t k = 0; k < v.keys.size(); ++k) {
            if (!pushValue(L, v.keys[k])) return false;
            if (!pushValue(L, v.vals[k])) return false;
            if (lua_isnil(L, -2)) lua_pop(L, 2);  // an entity that's gone, as a key
            else lua_rawset(L, -3);
        }
        if (v.v3) luaL_setmetatable(L, kV3Mt);
        break;
    }
    return true;
}

struct Shared {
    Value v;
    Script* owner = nullptr;
};
std::unordered_map<std::string, Shared> g_shared;  // util.share

Script* runningScript(const char* name) {
    for (auto& s : g_scripts)
        if (s->running && icmp(s->name.c_str(), name) == 0) return s.get();
    return nullptr;
}

// util.share(key, value): a copy of value that every script can read with util.shared(key) (nil removes it). It
// goes when the script that shared it stops.
int u_share(lua_State* L) {
    const std::string key = luaL_checkstring(L, 1);
    if (lua_isnoneornil(L, 2)) {
        g_shared.erase(key);
        return 0;
    }
    Shared sh;
    sh.owner = S(L);
    int budget = kMaxValueNodes;
    std::string err;
    if (!toValue(L, 2, sh.v, 0, budget, err)) return luaL_error(L, "util.share: %s", err.c_str());
    g_shared[key] = std::move(sh);
    return 0;
}
int u_shared(lua_State* L) {
    auto it = g_shared.find(luaL_checkstring(L, 1));
    if (it == g_shared.end()) return 0;
    if (!pushValue(L, it->second.v)) return luaL_error(L, "util.shared: out of stack");
    return 1;
}
// util.expose(name, fn): other scripts can run fn with util.call(this script, name, ...). nil removes it.
int u_expose(lua_State* L) {
    Script& s = *S(L);
    const std::string name = luaL_checkstring(L, 1);
    auto it = s.exports.find(name);
    if (it != s.exports.end()) {
        luaL_unref(L, LUA_REGISTRYINDEX, it->second);
        s.exports.erase(it);
    }
    if (lua_isnoneornil(L, 2)) return 0;
    luaL_checktype(L, 2, LUA_TFUNCTION);
    lua_pushvalue(L, 2);
    s.exports[name] = luaL_ref(L, LUA_REGISTRYINDEX);
    return 0;
}
// util.call(script, name, ...): runs what that script exposed as name, with copies of the arguments, and returns
// copies of what it returns. Errors in it are raised here. It runs to the end at once: it can't util.yield.
int u_call(lua_State* L) {
    Script& me = *S(L);
    const char* target = luaL_checkstring(L, 1);
    const std::string fname = luaL_checkstring(L, 2);
    Script* t = runningScript(target);
    if (!t) return luaL_error(L, "util.call: no script named %s is running", target);
    if (t == &me) return luaL_error(L, "util.call: %s is this script (call the function directly)", target);
    auto it = t->exports.find(fname);
    if (it == t->exports.end()) return luaL_error(L, "util.call: %s doesn't expose %s", target, fname.c_str());
    if (t->busy) return luaL_error(L, "util.call: %s is busy (it is calling into this script)", target);
    const int nargs = lua_gettop(L) - 2;
    std::vector<Value> args(size_t(std::max(0, nargs)));
    int budget = kMaxValueNodes;
    std::string err;
    for (int k = 0; k < nargs; ++k)
        if (!toValue(L, 3 + k, args[size_t(k)], 0, budget, err)) return luaL_error(L, "util.call: argument %d: %s", k + 1, err.c_str());

    lua_State* T = t->L;
    const int top = lua_gettop(T);
    bool ok = lua_checkstack(T, nargs + 2);
    if (ok) {
        lua_rawgeti(T, LUA_REGISTRYINDEX, it->second);
        for (const Value& a : args)
            if (!(ok = pushValue(T, a))) break;
    }
    if (!ok) {
        lua_settop(T, top);
        return luaL_error(L, "util.call: %s is out of stack", target);
    }
    lua_sethook(T, runaway, LUA_MASKCOUNT, 20000);
    const double t0 = util::now();
    t->busy = true;
    const int st = lua_pcall(T, nargs, LUA_MULTRET, 0);
    t->busy = false;
    t->cpuFrame += util::now() - t0;
    if (st != LUA_OK) {
        const std::string msg = lua_tostring(T, -1) ? lua_tostring(T, -1) : "error";
        lua_settop(T, top);
        return luaL_error(L, "%s.%s: %s", target, fname.c_str(), msg.c_str());
    }
    const int nres = lua_gettop(T) - top;
    std::vector<Value> res(static_cast<size_t>(nres));
    budget = kMaxValueNodes;
    for (int k = 0; k < nres && ok; ++k) ok = toValue(T, top + 1 + k, res[size_t(k)], 0, budget, err);
    lua_settop(T, top);
    if (!ok) return luaL_error(L, "util.call: what %s.%s returned: %s", target, fname.c_str(), err.c_str());
    for (const Value& r : res)
        if (!pushValue(L, r)) return luaL_error(L, "util.call: out of stack");
    return nres;
}
int u_isScriptRunning(lua_State* L) {
    lua_pushboolean(L, runningScript(luaL_checkstring(L, 1)) != nullptr);
    return 1;
}
// util.get_frame_time(): this script's Lua time per frame in ms (smoothed), and the recent worst.
int u_frameTime(lua_State* L) {
    lua_pushnumber(L, S(L)->cpuAvg);
    lua_pushnumber(L, S(L)->cpuPeak);
    return 2;
}

// ---- hotkeys -------------------------------------------------------------------------------------------------
// util.register_hotkey(key, fn): fn runs (as a new thread) when the key is pressed; returns an id for
// util.remove_hotkey. Keys: "F5", "Ctrl+F5", "K", a key code. Not while a text box is open.
int u_registerHotkey(lua_State* L) {
    Script& s = *S(L);
    const Combo c = comboArg(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (int(s.hotkeys.size()) >= kMaxHotkeys) return luaL_error(L, "too many hotkeys (%d)", kMaxHotkeys);
    Script::Hotkey h;
    h.id = s.nextHotkey++;
    h.combo = c;
    lua_pushvalue(L, 2);
    h.fn = luaL_ref(L, LUA_REGISTRYINDEX);
    s.hotkeys.push_back(h);
    lua_pushinteger(L, h.id);
    return 1;
}
int u_removeHotkey(lua_State* L) {
    Script& s = *S(L);
    const lua_Integer id = luaL_checkinteger(L, 1);
    for (size_t k = 0; k < s.hotkeys.size(); ++k)
        if (s.hotkeys[k].id == id) {
            luaL_unref(L, LUA_REGISTRYINDEX, s.hotkeys[k].fn);
            s.hotkeys.erase(s.hotkeys.begin() + long(k));
            lua_pushboolean(L, 1);
            return 1;
        }
    lua_pushboolean(L, 0);
    return 1;
}

// ---- menu --------------------------------------------------------------------------------------------------
// A reference is (page + 1) << 16 | (row + 1); row 0 is the page itself (menu.my_root()).
lua_Integer makeRef(int page, int row) { return (lua_Integer(page + 1) << 16) | lua_Integer(row + 1); }

Row* rowOf(Script& s, lua_Integer ref) {
    if (ref <= 0 || (ref >> 16) > kMaxPages) return nullptr;
    const int page = int(ref >> 16) - 1, row = int(ref & 0xFFFF) - 1;
    if (page < 0 || page >= int(s.pages.size()) || row < 0 || row >= int(s.pages[size_t(page)].rows.size())) return nullptr;
    Row* r = s.pages[size_t(page)].rows[size_t(row)].get();
    return r->removed ? nullptr : r;
}
Row& checkRow(lua_State* L, int idx) {
    Row* r = rowOf(*S(L), luaL_checkinteger(L, idx));
    if (!r) luaL_argerror(L, idx, "not a menu row (or it was deleted)");
    return *r;
}

// The page a parent reference stands for: the root, or the page a menu.list row opens.
int parentPage(lua_State* L, int idx) {
    Script& s = *S(L);
    const lua_Integer ref = luaL_checkinteger(L, idx);
    if (ref <= 0 || (ref >> 16) > kMaxPages) return luaL_argerror(L, idx, "invalid parent");
    const int page = int(ref >> 16) - 1, row = int(ref & 0xFFFF) - 1;
    if (page >= 0 && page < int(s.pages.size()) && row == -1) return page;
    Row* r = rowOf(s, ref);
    if (!r || r->kind != RowKind::Link || r->page < 0)
        return luaL_argerror(L, idx, "expected a root, category or list");
    return r->page;
}

void rebuildPage(int uiId, ui::Menu& m);

int newPage(Script& s, const std::string& title) {
    if (int(s.pages.size()) >= kMaxPages) return -1;
    int id;
    if (!g_freeUi.empty()) {
        id = g_freeUi.back();
        g_freeUi.pop_back();
        ui::get(id).title = title;
    } else {
        id = ui::create(title.c_str());
        ui::get(id).rebuild = [id](ui::Menu& m) { rebuildPage(id, m); };
    }
    s.pages.emplace_back();
    s.pages.back().title = title;
    s.pages.back().ui = id;
    g_uiOwner[id] = {&s, int(s.pages.size()) - 1};
    return int(s.pages.size()) - 1;
}

std::string optString(lua_State* L, int idx) {
    return lua_type(L, idx) == LUA_TSTRING ? std::string(lua_tostring(L, idx)) : std::string();
}

// ---- saved values (scripts\state\<script>.ini) ----------------------------------------------------------------
// A key in the state file: one line, no '='.
std::string stateKey(std::string k) {
    for (char& c : k)
        if (c == '=' || c == '\r' || c == '\n') c = '_';
    k = util::trim(k);
    if (!k.empty() && (k[0] == '#' || k[0] == ';' || k[0] == '[')) k.insert(k.begin(), '_');
    return util::utf8Prefix(k, 200);
}
std::wstring stateFile(const Script& s) {
    const std::wstring d = scriptsDir() + L"state\\";
    CreateDirectoryW(d.c_str(), nullptr);
    return d + util::toWide(s.name) + L".ini";
}
bool stateHas(const util::Ini& ini, const std::string& k, std::string* v) {
    for (const auto& p : ini.kv)
        if (p.first == k) {
            *v = p.second;
            return true;
        }
    return false;
}
std::string stateSignature(const util::Ini& ini) {
    std::string sig;
    for (const auto& p : ini.kv) sig += p.first + "=" + p.second + "\n";
    return sig;
}
// The key you set for a row in its script's Hotkeys page (kept by the row's name).
void userHotkey(Script& s, Row& r) {
    std::string v;
    r.userVk = 0;
    if (!stateHas(s.state, "hotkey." + r.key, &v)) return;
    if (util::lower(v) == "none") r.userVk = -1;
    else r.userVk = ui::keyFromName(v);
}
Combo rowCombo(const Row& r) {
    if (r.userVk > 0) return Combo{r.userVk, 0};
    if (r.userVk < 0) return Combo{};
    return r.hotkey;
}

uint32_t colourRgba(const Row& r) {
    const auto ch = [&](int k) { return uint32_t(std::clamp(r.col[k], 0.f, 1.f) * 255.f + 0.5f); };
    return ch(0) << 24 | ch(1) << 16 | ch(2) << 8 | ch(3);
}
std::string colourHex(const Row& r) {
    const uint32_t c = colourRgba(r);
    return r.alpha ? util::fmt("%08X", c) : util::fmt("%06X", c >> 8);
}
// Sets a colour row from 0xRRGGBBAA, and its sliders and hex row with it.
void setColour(Row& r, uint32_t c) {
    for (int k = 0; k < 4; ++k) r.col[k] = float((c >> (24 - 8 * k)) & 0xFF) / 255.f;
    if (!r.alpha) r.col[3] = 1;
    for (int k = 0; k < 4; ++k)
        if (r.parts[k]) r.parts[k]->i = int(std::lround(r.col[k] * 255.f));
    if (r.parts[4]) r.parts[4]->text = colourHex(r);
}
// "RRGGBB" or "RRGGBBAA" (a # in front is fine); false if it isn't one.
bool parseHex(std::string h, bool alpha, uint32_t* out) {
    h = util::trim(h);
    if (!h.empty() && h[0] == '#') h.erase(0, 1);
    if (h.size() != 6 && h.size() != 8) return false;
    for (char c : h)
        if (!isxdigit(static_cast<unsigned char>(c))) return false;
    uint32_t v = uint32_t(strtoul(h.c_str(), nullptr, 16));
    if (h.size() == 6 || !alpha) v = (h.size() == 6 ? v << 8 : v & 0xFFFFFF00u) | 0xFF;
    *out = v;
    return true;
}

// What a row's callback and menu.get_value get.
void pushRowValue(lua_State* L, const Row& r) {
    switch (r.kind) {
    case RowKind::Toggle: lua_pushboolean(L, r.b); break;
    case RowKind::Int: lua_pushinteger(L, r.i); break;
    case RowKind::Float: lua_pushinteger(L, lua_Integer(std::lround(r.f * 100.f))); break;
    case RowKind::List: lua_pushinteger(L, r.values[size_t(r.i)]); break;
    case RowKind::Readonly: case RowKind::Text: lua_pushstring(L, r.text.c_str()); break;
    case RowKind::Colour: {
        lua_createtable(L, 0, 4);
        static const char* const names[] = {"r", "g", "b", "a"};
        for (int k = 0; k < 4; ++k) {
            lua_pushnumber(L, r.col[k]);
            lua_setfield(L, -2, names[k]);
        }
        break;
    }
    default: lua_pushnil(L); break;
    }
}
// Runs the row's on_change with its value, as a press would.
void fireChange(Script* s, Row* r) {
    callback(s, s->gen, r->fn, [r](lua_State* L) { pushRowValue(L, *r); });
}

std::string rowState(const Row& r) {
    switch (r.kind) {
    case RowKind::Toggle: return r.b ? "1" : "0";
    case RowKind::Int: return std::to_string(r.i);
    case RowKind::Float: return std::to_string(std::lround(r.f * 100.f));
    case RowKind::List: return std::to_string(r.values[size_t(r.i)]);
    case RowKind::Text: return r.text;
    case RowKind::Colour: return colourHex(r);
    default: return "";
    }
}
// Puts a saved value back; true if it changed the row.
bool applyState(Row& r, const std::string& v) {
    char* end = nullptr;
    const long long n = strtoll(v.c_str(), &end, 10);
    const bool isNum = !v.empty() && end && *end == 0;
    switch (r.kind) {
    case RowKind::Toggle: {
        const bool b = v == "1" || util::lower(v) == "true";
        if (b == r.b) return false;
        r.b = b;
        return true;
    }
    case RowKind::Int: {
        if (!isNum) return false;
        const int i = int(std::clamp<long long>(n, r.imin, r.imax));
        if (i == r.i) return false;
        r.i = i;
        return true;
    }
    case RowKind::Float: {
        if (!isNum) return false;
        const float f = std::clamp(float(n) / 100.f, r.fmin, r.fmax);
        if (std::lround(f * 100.f) == std::lround(r.f * 100.f)) return false;
        r.f = f;
        return true;
    }
    case RowKind::List:
        if (!isNum) return false;
        for (size_t k = 0; k < r.values.size(); ++k)
            if (r.values[k] == n) {
                if (int(k) == r.i) return false;
                r.i = int(k);
                return true;
            }
        return false;
    case RowKind::Text:
        if (v == r.text) return false;
        r.text = util::utf8Prefix(v, 120);
        return true;
    case RowKind::Colour: {
        uint32_t c;
        if (!parseHex(v, r.alpha, &c) || c == colourRgba(r)) return false;
        setColour(r, c);
        return true;
    }
    default: return false;
    }
}
// Writes the state file if a saved value (or a hotkey you set) changed since it was last written.
void saveState(Script& s) {
    bool any = false;
    for (Page& pg : s.pages)
        for (auto& up : pg.rows)
            if (up->persist && !up->removed) {
                s.state.set(up->key, rowState(*up));
                any = true;
            }
    if (!any && s.state.kv.empty()) return;
    std::string sig = stateSignature(s.state);
    if (sig == s.stateSaved) return;
    s.stateSaved = std::move(sig);
    s.state.save(stateFile(s), "# splitpath-kerosene: a Lua script's saved menu values and hotkeys\n");
}

// parent, name, command names (ignored: there's no command box), help: the start of every menu.* row.
Row& addRow(lua_State* L, RowKind kind, lua_Integer* ref) {
    Script& s = *S(L);
    const int page = parentPage(L, 1);
    Page& pg = s.pages[size_t(page)];
    if (pg.rows.size() >= kMaxRows) luaL_error(L, "too many rows on one page (%d)", int(kMaxRows));
    const char* label = luaL_checkstring(L, 2);
    pg.rows.push_back(std::make_unique<Row>());
    Row& r = *pg.rows.back();
    r.kind = kind;
    r.label = util::utf8Prefix(label, 80);
    r.desc = util::utf8Prefix(optString(L, 4), 400);
    r.key = stateKey(pg.title + "/" + r.label);
    userHotkey(s, r);
    *ref = makeRef(page, int(pg.rows.size()) - 1);
    s.dirty = true;
    return r;
}

int storeFn(lua_State* L, int idx) {
    if (lua_isnoneornil(L, idx)) return LUA_NOREF;
    luaL_checktype(L, idx, LUA_TFUNCTION);
    lua_pushvalue(L, idx);
    return luaL_ref(L, LUA_REGISTRYINDEX);
}

int mn_root(lua_State* L) {
    lua_pushinteger(L, makeRef(0, -1));
    return 1;
}
// Each script owns its rows and references. Only the renderer combines them.
int mn_category(lua_State* L) {
    luaL_checktype(L, 1, LUA_TSTRING);
    size_t len;
    const char* name = lua_tolstring(L, 1, &len);
    Script& s = *S(L);
    for (const Category& c : g_categories) {
        if (std::string_view(name, len) != c.name) continue;
        for (size_t i = 0; i < s.pages.size(); ++i) {
            if (s.pages[i].ui != c.ui) continue;
            lua_pushinteger(L, makeRef(int(i), -1));
            return 1;
        }
        if (int(s.pages.size()) >= kMaxPages) return luaL_error(L, "too many pages (%d)", kMaxPages);
        s.pages.emplace_back();
        Page& pg = s.pages.back();
        pg.title = c.name;
        pg.ui = c.ui;
        pg.category = true;
        g_listDirty = true;
        lua_pushinteger(L, makeRef(int(s.pages.size()) - 1, -1));
        return 1;
    }
    return luaL_argerror(L, 1, "unknown menu category");
}
// menu.list(parent, name, cmds, help)
int mn_list(lua_State* L) {
    lua_Integer ref;
    if (int(S(L)->pages.size()) >= kMaxPages) return luaL_error(L, "too many pages (%d)", kMaxPages);
    Row& r = addRow(L, RowKind::Link, &ref);
    r.page = newPage(*S(L), r.label);
    if (r.page < 0) return luaL_error(L, "too many pages (%d)", kMaxPages);
    lua_pushinteger(L, ref);
    return 1;
}
// menu.action(parent, name, cmds, help, on_click)
int mn_action(lua_State* L) {
    lua_Integer ref;
    Row& r = addRow(L, RowKind::Action, &ref);
    r.fn = storeFn(L, 5);
    lua_pushinteger(L, ref);
    return 1;
}
// menu.toggle(parent, name, cmds, help, on_change(on), default_on)
int mn_toggle(lua_State* L) {
    lua_Integer ref;
    Row& r = addRow(L, RowKind::Toggle, &ref);
    r.fn = storeFn(L, 5);
    r.b = lua_toboolean(L, 6) != 0;
    lua_pushinteger(L, ref);
    return 1;
}
// menu.slider(parent, name, cmds, help, min, max, default, step, on_change(value))
int mn_slider(lua_State* L) {
    lua_Integer ref;
    Row& r = addRow(L, RowKind::Int, &ref);
    r.imin = int(luaL_checkinteger(L, 5));
    r.imax = std::max(r.imin, int(luaL_checkinteger(L, 6)));
    r.i = std::min(std::max(int(luaL_optinteger(L, 7, r.imin)), r.imin), r.imax);
    r.istep = std::max(1, int(luaL_optinteger(L, 8, 1)));
    r.fn = storeFn(L, 9);
    lua_pushinteger(L, ref);
    return 1;
}
// menu.slider_float(parent, name, cmds, help, min, max, default, step, on_change(value)): hundredths
// (min 0, max 500, default 150 is 0.00 to 5.00, starting at 1.50); on_change gets the hundredths too.
int mn_sliderFloat(lua_State* L) {
    lua_Integer ref;
    Row& r = addRow(L, RowKind::Float, &ref);
    r.fmin = float(luaL_checknumber(L, 5)) / 100.f;
    r.fmax = std::max(r.fmin, float(luaL_checknumber(L, 6)) / 100.f);
    r.f = std::min(std::max(float(luaL_optnumber(L, 7, r.fmin * 100.f)) / 100.f, r.fmin), r.fmax);
    r.fstep = std::max(0.01f, float(luaL_optnumber(L, 8, 1)) / 100.f);
    r.fn = storeFn(L, 9);
    lua_pushinteger(L, ref);
    return 1;
}
// menu.list_select(parent, name, cmds, help, options, default, on_change(value)). Options: names ({"A", "B"}: the
// value is the position, from 1), or {value, "name"} pairs ({{10, "Slow"}, {20, "Fast"}}). default is a value.
int mn_listSelect(lua_State* L) {
    lua_Integer ref;
    luaL_checktype(L, 5, LUA_TTABLE);
    const lua_Integer n = luaL_len(L, 5);
    Row& r = addRow(L, RowKind::List, &ref);
    for (lua_Integer k = 1; k <= n && k <= 200; ++k) {
        lua_rawgeti(L, 5, k);
        if (lua_type(L, -1) == LUA_TTABLE) {
            lua_rawgeti(L, -1, 1);
            lua_rawgeti(L, -2, 2);
            const bool pair = lua_isinteger(L, -2) && lua_type(L, -1) == LUA_TSTRING;
            r.values.push_back(pair ? lua_tointeger(L, -2) : k);
            r.opts.push_back(pair ? lua_tostring(L, -1) : lua_type(L, -2) == LUA_TSTRING ? lua_tostring(L, -2) : "?");
            lua_pop(L, 2);
        } else {
            r.values.push_back(k);
            r.opts.push_back(luaL_tolstring(L, -1, nullptr));
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }
    if (r.opts.empty()) {
        r.opts.push_back("(none)");
        r.values.push_back(0);
    }
    const lua_Integer def = luaL_optinteger(L, 6, r.values[0]);
    for (size_t k = 0; k < r.values.size(); ++k)
        if (r.values[k] == def) r.i = int(k);
    r.fn = storeFn(L, 7);
    lua_pushinteger(L, ref);
    return 1;
}
// menu.text_input(parent, name, cmds, help, on_change(text), default)
int mn_textInput(lua_State* L) {
    lua_Integer ref;
    Row& r = addRow(L, RowKind::Text, &ref);
    r.fn = storeFn(L, 5);
    r.text = optString(L, 6);
    lua_pushinteger(L, ref);
    return 1;
}
// menu.divider(parent, name)
int mn_divider(lua_State* L) {
    lua_Integer ref;
    addRow(L, RowKind::Divider, &ref);
    lua_pushinteger(L, ref);
    return 1;
}
// menu.readonly(parent, name, value)
int mn_readonly(lua_State* L) {
    lua_Integer ref;
    Row& r = addRow(L, RowKind::Readonly, &ref);
    r.desc.clear();
    r.text = util::utf8Prefix(lua_isnoneornil(L, 3) ? std::string() : std::string(luaL_tolstring(L, 3, nullptr)), 120);
    lua_pushinteger(L, ref);
    return 1;
}
// Negative handles index this fixed list. A new menu row can't silently grant Lua access to a dialog,
// script management or a destructive action. Only follow existing links on static pages, never rebuild.
struct Builtin {
    const char* path;  // the path scripts use (docs/LUA.md); kept the same when the menu moves
    const char* real;  // where the row is now: root page name, then links ('>') from it
    ui::Type type;
};
// 0.11.0 reorganized the menu (Vehicle Options became Vehicle with sub-pages, Player split into sub-pages), so each public
// path names its row's real place. The main menu is rebuilt each time it opens, so the walk starts at the root page
// main.cpp registered (setRoot), never at the main menu.
constexpr Builtin kBuiltins[] = {
    {"Vehicle Options>Increased Mass", "Vehicle>Protection & Repair>Increased Mass", ui::Type::Toggle},
    {"Vehicle Options>Mass Strength", "Vehicle>Protection & Repair>Mass Strength", ui::Type::List},
    {"Vehicle Options>Auto Repair", "Vehicle>Protection & Repair>Auto Repair", ui::Type::Toggle},
    {"Vehicle Options>Infinite Fuel", "Vehicle>Fuel & Keys>Infinite Fuel", ui::Type::Toggle},
    {"Vehicle Options>Indestructible", "Vehicle>Protection & Repair>Indestructible", ui::Type::Toggle},
    {"Vehicle Options>Engine Power", "Vehicle>Performance>Engine Power", ui::Type::List},
    {"Vehicle Options>Top Speed Boost", "Vehicle>Performance>Top Speed Boost", ui::Type::Int},
    {"Vehicle Options>Instant Repair", "Vehicle>Instant Repair", ui::Type::Action},
    {"Vehicle Options>Fix Tyres", "Vehicle>Protection & Repair>Fix Tyres", ui::Type::Action},
    {"Vehicle Options>Refuel", "Vehicle>Fuel & Keys>Refuel", ui::Type::Action},
    {"Vehicle Options>Max Performance", "Vehicle>Performance>Max Performance", ui::Type::Action},
    {"Vehicle Options>Speed Boost", "Vehicle>Performance>Speed Boost", ui::Type::Action},
    {"Vehicle Options>Stop", "Vehicle>Performance>Stop", ui::Type::Action},
    {"Vehicle Options>Flip Upright", "Vehicle>Flip Upright", ui::Type::Action},
    {"Vehicle Options>Speedometer>Show Speedometer", "Vehicle>Speedometer>Show Speedometer", ui::Type::Toggle},
    {"Vehicle Options>Speedometer>Units", "Vehicle>Speedometer>Units", ui::Type::List},
    {"Vehicle Options>Speedometer>Position", "Vehicle>Speedometer>Position", ui::Type::List},
    {"Vehicle Options>Speedometer>Reset Peak Speed", "Vehicle>Speedometer>Reset Peak Speed", ui::Type::Action},
    {"Player>God Mode", "Player>God Mode", ui::Type::Toggle},
    {"Player>Heal & Restore Vitals", "Player>Heal & Restore Vitals", ui::Type::Action},
    {"Player>Never Wanted", "Player>Wanted Level>Never Wanted", ui::Type::Toggle},
    {"Player>Unlimited Stamina", "Player>Health & Abilities>Unlimited Stamina", ui::Type::Toggle},
    {"Player>Unlimited Focus", "Player>Health & Abilities>Unlimited Focus", ui::Type::Toggle},
    {"Player>Refill Focus", "Player>Health & Abilities>Refill Focus", ui::Type::Action},
    {"Player>No Ragdoll", "Player>Health & Abilities>No Ragdoll", ui::Type::Toggle},
    {"Player>Run Speed", "Player>Movement>Run Speed", ui::Type::Float},
    {"Player>Invisible", "Player>Health & Abilities>Invisible", ui::Type::Toggle},
    {"Player>Police Ignore You", "Player>Wanted Level>Police Ignore You", ui::Type::Toggle},
    {"Player>Everyone Ignores You", "Player>Health & Abilities>Everyone Ignores You", ui::Type::Toggle},
    {"Player>Freeze Player", "Player>Movement>Freeze Player", ui::Type::Toggle},
    {"Player>Wanted Level>Stars", "Player>Wanted Level>Stars", ui::Type::Int},
    {"Player>Wanted Level>Clear Wanted Level", "Player>Wanted Level>Clear Wanted Level", ui::Type::Action},
    {"Player>Wanted Level>Set Wanted Level", "Player>Wanted Level>Set Wanted Level", ui::Type::Action},
};
std::vector<std::pair<std::string, int>> g_roots;  // setRoot: "Player", "Vehicle"

const ui::Item* findBuiltin(const Builtin& b) {
    std::string_view path(b.real);
    size_t sep = path.find('>');
    int page = -1;
    for (const auto& r : g_roots)
        if (path.substr(0, sep) == r.first) page = r.second;
    if (page < 0 || sep == std::string_view::npos) return nullptr;
    path.remove_prefix(sep + 1);
    for (;;) {
        const auto& m = ui::get(page);
        if (m.rebuild) return nullptr;
        sep = path.find('>');
        const std::string label = i18n::tr(path.substr(0, sep));
        const ui::Item* match = nullptr;
        for (const auto& it : m.items) {
            if (it.label != label) continue;
            if (match || it.badge != ui::Badge::None) return nullptr;
            match = &it;
        }
        if (!match) return nullptr;
        if (sep == std::string_view::npos) return match->type == b.type ? match : nullptr;
        if (match->type != ui::Type::Link || match->target < 0 || match->fn) return nullptr;
        page = match->target;
        path.remove_prefix(sep + 1);
    }
}
int mn_refByPath(lua_State* L) {
    size_t len;
    luaL_checktype(L, 1, LUA_TSTRING);
    const char* str = luaL_checklstring(L, 1, &len);
    if (len > 256 || len != strlen(str)) return luaL_argerror(L, 1, "bad menu path");
    std::string path(str);
    if (path.compare(0, 9, "Vehicles>") == 0) path.replace(0, 8, "Vehicle Options");
    for (size_t i = 0; i < std::size(kBuiltins); ++i) {
        if ((path == kBuiltins[i].path || path == kBuiltins[i].real) && findBuiltin(kBuiltins[i])) {
            lua_pushinteger(L, -1 - lua_Integer(i));
            return 1;
        }
    }
    lua_pushnil(L);
    return 1;
}
enum class Operation { Read, Write, Trigger };
int builtinOp(lua_State* L, lua_Integer ref, Operation op) {
    const ui::Item* it = ref < 0 && ref >= -lua_Integer(std::size(kBuiltins)) ? findBuiltin(kBuiltins[size_t(-1 - ref)]) : nullptr;
    if (!it) return luaL_argerror(L, 1, "unavailable built-in menu row");
    const bool read = op == Operation::Read, trigger = op == Operation::Trigger;
    bool changed = false;
    switch (it->type) {
    case ui::Type::Action:
        if (!trigger || !it->fn) return luaL_error(L, "use menu.trigger on actions");
        changed = true;
        break;
    case ui::Type::Toggle:
        if (read) return lua_pushboolean(L, *it->b), 1;
        if (!trigger) luaL_checktype(L, 2, LUA_TBOOLEAN);
        changed = trigger || *it->b != (lua_toboolean(L, 2) != 0);
        if (changed) *it->b = !*it->b;
        break;
    case ui::Type::Int:
    case ui::Type::List: {
        const bool list = it->type == ui::Type::List;
        if (read) return lua_pushinteger(L, lua_Integer(*it->i) + (list ? 1 : 0)), 1;
        if (trigger) return luaL_error(L, "use menu.set_value on numbers and lists");
        const lua_Integer n = luaL_checkinteger(L, 2);
        if (list ? (n < 1 || n > lua_Integer(it->opts.size())) : (n < it->imin || n > it->imax))
            return luaL_argerror(L, 2, "value outside the menu range");
        const int v = int(n) - (list ? 1 : 0);
        changed = *it->i != v;
        *it->i = v;
        break;
    }
    case ui::Type::Float: {
        if (read) return lua_pushnumber(L, *it->f), 1;
        if (trigger) return luaL_error(L, "use menu.set_value on numbers and lists");
        const double v = luaL_checknumber(L, 2);
        if (!std::isfinite(v) || v < it->fmin || v > it->fmax) return luaL_argerror(L, 2, "value outside the menu range");
        changed = *it->f != float(v);
        *it->f = float(v);
        break;
    }
    default: return luaL_error(L, "unsupported menu row");
    }
    if (changed && it->fn) {
        auto action = it->fn;  // the callback may replace the row
        action();
    }
    return 0;
}
int mn_trigger(lua_State* L) {
    return builtinOp(L, luaL_checkinteger(L, 1), Operation::Trigger);
}
int mn_getValue(lua_State* L) {
    const lua_Integer ref = luaL_checkinteger(L, 1);
    if (ref < 0) return builtinOp(L, ref, Operation::Read);
    pushRowValue(L, checkRow(L, 1));
    return 1;
}
// menu.colour(parent, name, cmds, help, default, transparency, on_change(colour)): a row that opens a page with
// red, green, blue (and opacity, if transparency isn't false) sliders and a hex box. Colours are {r=, g=, b=, a=}
// in 0..1, as directx takes them; default can also be 0xRRGGBBAA.
int mn_colour(lua_State* L) {
    Script& s = *S(L);
    lua_Integer ref;
    if (int(s.pages.size()) >= kMaxPages) return luaL_error(L, "too many pages (%d)", kMaxPages);
    Row& r = addRow(L, RowKind::Colour, &ref);
    const uint32_t c = colourArg(L, 5, 0xFFFFFFFF);
    r.alpha = lua_isnoneornil(L, 6) || lua_toboolean(L, 6);
    r.fn = storeFn(L, 7);
    r.page = newPage(s, r.label);
    if (r.page < 0) return luaL_error(L, "too many pages (%d)", kMaxPages);
    Page& pg = s.pages[size_t(r.page)];
    static const char* const names[] = {"Red", "Green", "Blue", "Opacity"};
    for (int k = 0; k < (r.alpha ? 5 : 4); ++k) {
        const int comp = k < (r.alpha ? 4 : 3) ? k : 4;
        pg.rows.push_back(std::make_unique<Row>());
        Row& p = *pg.rows.back();
        p.colourOf = &r;
        p.comp = comp;
        if (comp < 4) {
            p.kind = RowKind::Int;
            p.label = names[comp];
            p.desc = "0 to 255.";
            p.imin = 0;
            p.imax = 255;
            p.istep = 5;
        } else {
            p.kind = RowKind::Text;
            p.label = "Hex";
            p.desc = r.alpha ? "Type the colour as RRGGBBAA (or RRGGBB)." : "Type the colour as RRGGBB.";
        }
        r.parts[comp] = &p;
    }
    setColour(r, c);
    lua_pushinteger(L, ref);
    return 1;
}
// menu.persist(ref [, key]): the row's value is saved (scripts\state\<script>.ini) and put back the next time the
// script makes the row: on_change runs then if the saved value differs. key: the name it's saved under (default
// "Page/Label"). Toggles, sliders, list_selects, text_inputs and colours.
int mn_persist(lua_State* L) {
    Script& s = *S(L);
    Row& r = checkRow(L, 1);
    switch (r.kind) {
    case RowKind::Toggle: case RowKind::Int: case RowKind::Float: case RowKind::List: case RowKind::Text: case RowKind::Colour:
        break;
    default: return luaL_argerror(L, 1, "a toggle, slider, list_select, text_input or colour row");
    }
    if (!lua_isnoneornil(L, 2)) {
        r.key = stateKey(luaL_checkstring(L, 2));
        userHotkey(s, r);
    }
    r.persist = true;
    std::string v;
    if (stateHas(s.state, r.key, &v) && applyState(r, v)) {
        fireChange(&s, &r);
        s.dirty = true;
    }
    lua_pushvalue(L, 1);
    return 1;
}
// menu.set_hotkey(ref, key): the script's key for an action (runs it) or a toggle (flips it); nil removes it.
// You can change it in the script's Hotkeys page in Manage Scripts.
int mn_setHotkey(lua_State* L) {
    Row& r = checkRow(L, 1);
    if (r.kind != RowKind::Action && r.kind != RowKind::Toggle) return luaL_argerror(L, 1, "an action or toggle row");
    r.hotkey = lua_isnoneornil(L, 2) ? Combo{} : comboArg(L, 2);
    S(L)->dirty = true;
    g_listDirty = true;
    return 0;
}
int mn_getHotkey(lua_State* L) {
    const Combo c = rowCombo(checkRow(L, 1));
    if (!c.vk) return 0;
    lua_pushstring(L, comboLabel(c).c_str());
    return 1;
}
// menu.set_value(ref, value): a toggle that changes runs its on_change, like a press would.
int mn_setValue(lua_State* L) {
    const lua_Integer handle = luaL_checkinteger(L, 1);
    if (handle < 0) return builtinOp(L, handle, Operation::Write);
    Script* s = S(L);
    Row& r = checkRow(L, 1);
    switch (r.kind) {
    case RowKind::Toggle: {
        const bool v = lua_toboolean(L, 2) != 0;
        if (v != r.b) {
            r.b = v;
            Row* p = &r;
            callback(s, s->gen, r.fn, [p](lua_State* l) { lua_pushboolean(l, p->b); });
        }
        break;
    }
    case RowKind::Int: r.i = std::min(std::max(int(toInt(L, 2)), r.imin), r.imax); break;
    case RowKind::Float: r.f = std::min(std::max(float(lua_tonumber(L, 2)) / 100.f, r.fmin), r.fmax); break;
    case RowKind::List: {
        const lua_Integer v = toInt(L, 2);
        for (size_t k = 0; k < r.values.size(); ++k)
            if (r.values[k] == v) r.i = int(k);
        break;
    }
    case RowKind::Readonly: case RowKind::Text:
        r.text = util::utf8Prefix(luaL_tolstring(L, 2, nullptr), 120);
        lua_pop(L, 1);
        break;
    case RowKind::Colour: setColour(r, colourArg(L, 2, colourRgba(r))); break;
    default: break;
    }
    s->dirty = true;
    return 0;
}
// menu.set_menu_name(ref, name). On menu.my_root() it names the script's page (and its row in Lua Scripts).
int mn_setName(lua_State* L) {
    Script& s = *S(L);
    const lua_Integer ref = luaL_checkinteger(L, 1);
    if (ref <= 0 || (ref >> 16) > kMaxPages) return luaL_argerror(L, 1, "invalid script menu reference");
    const int page = int(ref >> 16) - 1;
    if ((ref & 0xFFFF) == 0 && page >= 0 && page < int(s.pages.size())) {
        Page& pg = s.pages[size_t(page)];
        if (pg.category) return luaL_argerror(L, 1, "cannot rename a shared category");
        pg.title = util::utf8Prefix(luaL_checkstring(L, 2), 80);
        ui::get(pg.ui).title = pg.title;
        g_listDirty = true;
        return 0;
    }
    Row& r = checkRow(L, 1);
    r.label = util::utf8Prefix(luaL_checkstring(L, 2), 80);
    if (r.kind == RowKind::Link && r.page >= 0) {
        Page& pg = S(L)->pages[size_t(r.page)];
        pg.title = r.label;
        ui::get(pg.ui).title = r.label;
    }
    S(L)->dirty = true;
    return 0;
}
int mn_setHelp(lua_State* L) {
    checkRow(L, 1).desc = util::utf8Prefix(luaL_checkstring(L, 2), 400);
    S(L)->dirty = true;
    return 0;
}
int mn_setVisible(lua_State* L) {
    checkRow(L, 1).visible = lua_toboolean(L, 2) != 0;
    S(L)->dirty = true;
    return 0;
}
int mn_delete(lua_State* L) {
    checkRow(L, 1).removed = true;
    S(L)->dirty = true;
    return 0;
}
int mn_isOpen(lua_State* L) {
    lua_pushboolean(L, ui::isOpen());
    return 1;
}

void appendRows(Script* s, Page& pg, ui::Menu& m) {
    const int gen = s->gen;
    for (auto& up : pg.rows) {
        Row* r = up.get();
        if (r->removed || !r->visible) continue;
        const Combo hk = rowCombo(*r);
        const std::string desc = hk.vk ? r->desc + (r->desc.empty() ? "" : " ") + "Hotkey: " + comboLabel(hk) + "." : r->desc;
        switch (r->kind) {
        case RowKind::Action:
            m.action(r->label, desc, [s, gen, fn = r->fn] { callback0(s, gen, fn); });
            break;
        case RowKind::Toggle:
            m.toggle(r->label, &r->b, desc, [s, gen, r] {
                callback(s, gen, r->fn, [r](lua_State* L) { lua_pushboolean(L, r->b); });
            });
            break;
        case RowKind::Int:
            if (r->colourOf) {  // a colour row's slider: the colour row's on_change gets the colour
                m.integer(r->label, &r->i, r->imin, r->imax, r->istep, "%d", r->desc, [s, gen, r] {
                    if (!s->running || s->gen != gen) return;
                    Row* o = r->colourOf;
                    o->col[r->comp] = float(r->i) / 255.f;
                    if (o->parts[4]) o->parts[4]->text = colourHex(*o);
                    callback(s, gen, o->fn, [o](lua_State* L) { pushRowValue(L, *o); });
                });
                break;
            }
            m.integer(r->label, &r->i, r->imin, r->imax, r->istep, "%d", r->desc, [s, gen, r] {
                callback(s, gen, r->fn, [r](lua_State* L) { lua_pushinteger(L, r->i); });
            });
            break;
        case RowKind::Colour:
            if (r->page >= 0) m.link(r->label, s->pages[size_t(r->page)].ui, r->desc).val([r] { return "#" + colourHex(*r); });
            break;
        case RowKind::Float:
            m.real(r->label, &r->f, r->fmin, r->fmax, r->fstep, "%.2f", r->desc, [s, gen, r] {
                callback(s, gen, r->fn, [r](lua_State* L) { lua_pushinteger(L, lua_Integer(std::lround(r->f * 100.f))); });
            });
            break;
        case RowKind::List:
            m.list(r->label, &r->i, r->opts, r->desc, [s, gen, r] {
                callback(s, gen, r->fn, [r](lua_State* L) { lua_pushinteger(L, r->values[size_t(r->i)]); });
            });
            break;
        case RowKind::Link:
            if (r->page >= 0) m.link(r->label, s->pages[size_t(r->page)].ui, r->desc);
            break;
        case RowKind::Divider:
            m.info(r->label.empty() ? std::string("--------") : "---- " + r->label + " ----", r->desc, [] { return std::string(); });
            break;
        case RowKind::Readonly:
            m.info(r->label, r->desc, [r] { return r->text; });
            break;
        case RowKind::Text:
            m.action(r->label, r->desc, [s, gen, r] {
                if (!s->running || s->gen != gen) return;
                ui::textInput(r->label, r->text, [s, gen, r](const std::string& v) {
                    if (!s->running || s->gen != gen) return;
                    if (Row* o = r->colourOf) {  // a colour row's hex box
                        uint32_t c;
                        if (!parseHex(v, o->alpha, &c)) {
                            util::notify("%s isn't a colour: type RRGGBB%s", v.c_str(), o->alpha ? " or RRGGBBAA" : "");
                            return;
                        }
                        setColour(*o, c);
                        s->dirty = true;
                        callback(s, gen, o->fn, [o](lua_State* L) { pushRowValue(L, *o); });
                        return;
                    }
                    r->text = util::utf8Prefix(v, 120);
                    callback(s, gen, r->fn, [r](lua_State* L) { lua_pushstring(L, r->text.c_str()); });
                });
            }).val([r] { return r->text.empty() ? std::string("(empty)") : r->text; });
            break;
        }
    }
}

void rebuildPage(int uiId, ui::Menu& m) {
    auto own = g_uiOwner.find(uiId);
    if (own == g_uiOwner.end()) {
        m.info("This script is stopped", "Switch it on again in Manage Scripts.");
        return;
    }
    Script* s = own->second.first;
    Page& pg = s->pages[size_t(own->second.second)];
    appendRows(s, pg, m);
    if (m.items.empty()) m.info("(nothing here yet)", "This script hasn't added anything to this page.");
}

// ---- the prelude: the parts of the API that are plain Lua ------------------------------------------------------
const char* const kPrelude = R"LUA(
local K = ...

-- v3: a table {x, y, z} with vector maths. v3(x, y, z), v3.new(x, y, z) or v3(other).
local V = K.v3mt
V.__index = V
local function new(x, y, z)
    if type(x) == "table" then return setmetatable({x = x.x or 0, y = x.y or 0, z = x.z or 0}, V) end
    return setmetatable({x = x or 0, y = y or 0, z = z or 0}, V)
end
v3 = setmetatable({new = new}, {__call = function(_, x, y, z) return new(x, y, z) end})
V.__add = function(a, b) return new(a.x + b.x, a.y + b.y, a.z + b.z) end
V.__sub = function(a, b) return new(a.x - b.x, a.y - b.y, a.z - b.z) end
V.__mul = function(a, b)
    if type(a) == "number" then a, b = b, a end
    if type(b) == "number" then return new(a.x * b, a.y * b, a.z * b) end
    return new(a.x * b.x, a.y * b.y, a.z * b.z)
end
V.__div = function(a, b) return new(a.x / b, a.y / b, a.z / b) end
V.__unm = function(a) return new(-a.x, -a.y, -a.z) end
V.__eq = function(a, b) return a.x == b.x and a.y == b.y and a.z == b.z end
V.__tostring = function(a) return string.format("v3(%.2f, %.2f, %.2f)", a.x, a.y, a.z) end
function V:get() return self.x, self.y, self.z end
function V:set(x, y, z) if type(x) == "table" then x, y, z = x.x, x.y, x.z end self.x, self.y, self.z = x, y, z return self end
function V:copy() return new(self) end
function V:add(o) self.x, self.y, self.z = self.x + o.x, self.y + o.y, self.z + o.z return self end
function V:sub(o) self.x, self.y, self.z = self.x - o.x, self.y - o.y, self.z - o.z return self end
function V:mul(f) self.x, self.y, self.z = self.x * f, self.y * f, self.z * f return self end
function V:div(f) self.x, self.y, self.z = self.x / f, self.y / f, self.z / f return self end
function V:magnitude() return math.sqrt(self.x * self.x + self.y * self.y + self.z * self.z) end
function V:distance(o) local dx, dy, dz = self.x - o.x, self.y - o.y, self.z - o.z return math.sqrt(dx * dx + dy * dy + dz * dz) end
function V:distance2d(o) local dx, dy = self.x - o.x, self.y - o.y return math.sqrt(dx * dx + dy * dy) end
function V:dot(o) return self.x * o.x + self.y * o.y + self.z * o.z end
function V:normalise() local m = self:magnitude() if m > 0 then self:div(m) end return self end
V.normalize = V.normalise

-- Threads. Everything runs as a coroutine: util.yield(ms) hands the frame back (0 or nothing: the next frame).
local yield = coroutine.yield
function util.yield(ms) yield("wait", ms or 0) end
util.yield_once = function() yield("wait", 0) end
function util.create_tick_handler(f)
    util.create_thread(function()
        while true do
            if f() == false then return end
            yield("wait", 0)
        end
    end)
end

-- Waits for a job on the worker fiber (spawning has to wait for the game).
local function await(id)
    if not id then return nil end
    while true do
        local ok, e = K.job(id)
        if ok ~= nil then return ok and e or nil, ok end
        yield("wait", 0)
    end
end

-- entities.create_ped([type,] model, pos, heading): model is a name from peds.txt, "0x..." or the 64-bit key.
function entities.create_ped(a, b, c, d)
    if b ~= nil and type(b) ~= "table" then return (await(K.spawn_ped(b, c, d))) end
    return (await(K.spawn_ped(a, b, c)))
end
function entities.create_vehicle(model, pos, heading) return (await(K.spawn_vehicle(model, pos, heading))) end
-- Arms a ped with one of Kerosene's weapon kits ("Random Gun", "Assault", "Pistols"...): waits until it's done.
function util.arm_ped(ped, kit) local _, ok = await(K.arm_ped(ped, kit)) return ok == true end

-- menu.toggle_loop(parent, name, cmds, help, on_tick, on_stop): on_tick runs every frame while it's on.
function menu.toggle_loop(parent, name, cmds, help, on_tick, on_stop)
    local token = 0
    local ref
    ref = menu.toggle(parent, name, cmds, help, function(on)
        token = token + 1
        if on then
            local mine = token
            util.create_thread(function()
                while token == mine do
                    if on_tick() == false then menu.set_value(ref, false) return end
                    yield("wait", 0)
                end
            end)
        elseif on_stop then
            on_stop()
        end
    end)
    return ref
end

print = util.log
os.exit = nil

-- Sandbox: files only inside the splitpath-kerosene folder (a relative path is inside scripts\), no programs, no
-- native libraries, no precompiled chunks. settings.ini lua_unrestricted=1 turns it off.
if not K.unrestricted then
    local sp = K.safe_path
    local open, lines, input, output = io.open, io.lines, io.input, io.output
    io.open = function(path, mode) return open(sp(path), mode) end
    io.lines = function(path, ...) if path == nil then return lines() end return lines(sp(path), ...) end
    io.input = function(f) if type(f) == "string" then f = sp(f) end return input(f) end
    io.output = function(f) if type(f) == "string" then f = sp(f) end return output(f) end
    io.popen = nil
    local remove, rename = os.remove, os.rename
    os.remove = function(path) return remove(sp(path)) end
    os.rename = function(a, b) return rename(sp(a), sp(b)) end
    os.execute, os.tmpname = nil, nil
    local lf, ld = loadfile, load
    loadfile = function(path, mode, ...)
        if select("#", ...) > 0 then return lf(sp(path), "t", ...) end
        return lf(sp(path), "t")
    end
    dofile = function(path) return assert(loadfile(path))() end
    load = function(chunk, name, mode, ...)
        if select("#", ...) > 0 then return ld(chunk, name, "t", ...) end
        return ld(chunk, name, "t")
    end
    package.loadlib = nil
    package.cpath = ""
    package.searchers[4], package.searchers[3] = nil, nil
end

-- filesystem.read / write: a whole file at once (inside the splitpath-kerosene folder).
function filesystem.read(path)
    local f, err = io.open(path, "rb")
    if not f then return nil, err end
    local text = f:read("a")
    f:close()
    return text
end
function filesystem.write(path, text)
    local f, err = io.open(path, "wb")
    if not f then return false, err end
    f:write(text)
    f:close()
    return true
end
)LUA";

// ---- peds and world helpers (API 5, splitpath-kerosene) ----------------------------------------------------------
// What the fork's scripts (Bodyguards & Peds, Duel...) need beyond the natives: splitpath-kerosene's own bodyguard squad,
// combat styles with this build's flag ids, driving tasks, its animations and World > Clear Area's sweep.
namespace pd = engine::ped;
const char* const kCombatFlagNames[] = {
    "AlwaysFight", "AlwaysFlee", "CanBeOverwhelmed", "CanCharge", "CanChaseTargetOnFoot", "CanCommandeerVehicles",
    "CanFightArmedPedsWhenNotArmed", "CanInvestigate", "DisableBulletReactions", "DisableEntryReactions",
    "DisableFleeFromCombat", "DisablePinnedDown", "DisableReactToBuddyShot", "DisableSeekDueToLineOfSight", "DoDrivebys",
    "FleeIfVehicleDamaged", "FleeWhilstInVehicle", "LeaveVehicles", "MaintainMinDistanceToTarget",
    "OpenCombatWhenDefensiveAreaIsReached", "PermitChargeBeyondDefensiveArea", "QuitWhenTargetFleesInteractionFight",
    "SwitchToAdvanceIfCantFindCover", "UseCover", "UseVehicle", "FleeIfAnyPassengerDamagedByTarget", "WaitToFleeUntilSiege",
    "WaitToFleeUntilBreach", "CanShootFromBoat", "AllowFleeAsAmbientBoatOwner",
    "FleeIfAmbientAndInDifferentInteriorThanTarget", "IntimidatedWhenDisarmed", "CanArrest", "CanExecuteTarget",
    "UseSweptSphereFriendlyBlockingDetection"};
static_assert(std::size(kCombatFlagNames) == size_t(engine::combat::Flag::Count), "combat flag names");

engine::Handle H(lua_State* L, int idx) { return toHandle(toEntity(L, idx)); }
int clampOpt(lua_State* L, int t, const char* field, int def, int count) {
    lua_getfield(L, t, field);
    const int v = lua_isnil(L, -1) ? def : int(toInt(L, -1));
    lua_pop(L, 1);
    return v < 0 ? 0 : v >= count ? count - 1 : v;
}
void flagList(lua_State* L, int t, const char* field, std::vector<engine::combat::Flag>* out) {
    lua_getfield(L, t, field);
    if (lua_istable(L, -1)) {
        const lua_Integer n = luaL_len(L, -1);
        for (lua_Integer i = 1; i <= n; ++i) {
            lua_rawgeti(L, -1, i);
            const char* name = lua_tostring(L, -1);
            bool found = false;
            for (size_t k = 0; name && k < std::size(kCombatFlagNames); ++k)
                if (icmp(name, kCombatFlagNames[k]) == 0) out->push_back(engine::combat::Flag(k)), found = true;
            lua_pop(L, 1);
            if (!found) luaL_error(L, "unknown combat flag '%s'", name ? name : "?");
        }
    }
    lua_pop(L, 1);
}

int pk_hireBodyguard(lua_State* L) {
    std::string why;
    const bool ok = bodyguards::recruit(H(L, 1), &why);
    lua_pushboolean(L, ok);
    if (ok) return 1;
    lua_pushstring(L, why.c_str());
    return 2;
}
int pk_ally(lua_State* L) {
    if (game::exists(toEntity(L, 1))) bodyguards::ally(H(L, 1));
    return 0;
}
int pk_bodyguards(lua_State* L) {
    const std::vector<engine::Handle> all = bodyguards::list();
    lua_createtable(L, int(all.size()), 0);
    for (size_t i = 0; i < all.size(); ++i) {
        pushEntity(L, ::toEntity(all[i]));
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    return 1;
}
int pk_isHuman(lua_State* L) {
    const Entity e = toEntity(L, 1);
    lua_pushboolean(L, game::exists(e) && game::isPed(e) && pd::isHuman(toHandle(e)));
    return 1;
}
// peds.combat_style(ped, {ability = 0..2, movement = 0..3, range = 0..3, target_loss = 0..2, on = {...}, off = {...}})
int pk_combatStyle(lua_State* L) {
    const engine::Handle p = H(L, 1);
    luaL_checktype(L, 2, LUA_TTABLE);
    namespace cb = engine::combat;
    cb::Style s;
    s.ability = cb::Ability(clampOpt(L, 2, "ability", 2, int(cb::Ability::Count)));
    s.movement = cb::Movement(clampOpt(L, 2, "movement", 0, int(cb::Movement::Count)));
    s.range = cb::Range(clampOpt(L, 2, "range", 2, int(cb::Range::Count)));
    s.targetLoss = cb::TargetLoss(clampOpt(L, 2, "target_loss", 1, int(cb::TargetLoss::Count)));
    flagList(L, 2, "on", &s.on);
    flagList(L, 2, "off", &s.off);
    if (game::exists(toEntity(L, 1))) cb::apply(p, s);
    return 0;
}
int pk_fight(lua_State* L) {
    if (game::exists(toEntity(L, 1)) && game::exists(toEntity(L, 2))) pd::fight(H(L, 1), H(L, 2));
    return 0;
}
int pk_inCombatWith(lua_State* L) {
    lua_pushboolean(L, game::exists(toEntity(L, 1)) && game::exists(toEntity(L, 2)) && pd::inCombatWith(H(L, 1), H(L, 2)));
    return 1;
}
int pk_ignoreEvents(lua_State* L) {
    if (game::exists(toEntity(L, 1))) pd::ignoreEvents(H(L, 1));
    return 0;
}
int pk_clearTasks(lua_State* L) {
    if (game::exists(toEntity(L, 1))) pd::clearTasks(H(L, 1), lua_toboolean(L, 2));
    return 0;
}
int pk_putInVehicle(lua_State* L) {
    const bool ok = game::exists(toEntity(L, 1)) && game::exists(toEntity(L, 2)) &&
                    pd::putInVehicle(H(L, 1), H(L, 2), int(luaL_optinteger(L, 3, -1)));
    lua_pushboolean(L, ok);
    return 1;
}
int pk_vehicleOf(lua_State* L) {
    if (!game::exists(toEntity(L, 1))) return 0;
    pushEntity(L, ::toEntity(pd::vehicleUsing(H(L, 1))));
    return 1;
}
engine::Vec3 vec(const Vector3& v) { return engine::Vec3{v.x, v.y, v.z}; }
// peds.drive_to(ped, vehicle, pos, speed_ms, style), drive_wander(ped, vehicle, speed_ms, style),
// drive_after(ped, vehicle, target, speed_ms, style): false when this build has no such task.
int pk_driveTo(lua_State* L) {
    const bool ok = game::exists(toEntity(L, 1)) && pd::driveTo(H(L, 1), H(L, 2), vec(toV3(L, 3)), float(luaL_checknumber(L, 4)),
                                                                uint32_t(luaL_optinteger(L, 5, 786603)));
    lua_pushboolean(L, ok);
    return 1;
}
int pk_driveWander(lua_State* L) {
    const bool ok = game::exists(toEntity(L, 1)) &&
                    pd::driveWander(H(L, 1), H(L, 2), float(luaL_checknumber(L, 3)), uint32_t(luaL_optinteger(L, 4, 786603)));
    lua_pushboolean(L, ok);
    return 1;
}
int pk_driveAfter(lua_State* L) {
    const Entity t = toEntity(L, 3);
    const bool isVeh = game::exists(t) && !game::isPed(t);
    const bool ok = game::exists(toEntity(L, 1)) && game::exists(t) &&
                    pd::driveAfter(H(L, 1), H(L, 2), toHandle(t), isVeh, float(luaL_checknumber(L, 4)),
                                   uint32_t(luaL_optinteger(L, 5, 786603)));
    lua_pushboolean(L, ok);
    return 1;
}
int pk_playRandomAnimation(lua_State* L) {
    const std::string name = anims::playRandomOn(toEntity(L, 1));
    if (name.empty()) return 0;
    lua_pushstring(L, name.c_str());
    return 1;
}
// peds.weapon_kits(): every name util.arm_ped takes. peds.weapon_categories(), peds.weapons_in(category): {name, hash}.
int pk_weaponKits(lua_State* L) {
    std::vector<std::string> all = {"Assault", "Close Quarters", "Marksman", "Heavy", "Random Loadout", "Gun + Sidearm", "Random Gun"};
    for (const std::string& c : weapons::npcCategories()) all.push_back(c);
    lua_createtable(L, int(all.size()), 0);
    for (size_t i = 0; i < all.size(); ++i) {
        lua_pushstring(L, all[i].c_str());
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    return 1;
}
int pk_weaponCategories(lua_State* L) {
    const std::vector<std::string> all = weapons::npcCategories();
    lua_createtable(L, int(all.size()), 0);
    for (size_t i = 0; i < all.size(); ++i) {
        lua_pushstring(L, all[i].c_str());
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    return 1;
}
int pk_weaponsIn(lua_State* L) {
    const auto all = weapons::npcWeaponsIn(luaL_checkstring(L, 1));
    lua_createtable(L, int(all.size()), 0);
    for (size_t i = 0; i < all.size(); ++i) {
        lua_createtable(L, 0, 2);
        lua_pushstring(L, all[i].first.c_str());
        lua_setfield(L, -2, "name");
        lua_pushinteger(L, lua_Integer(all[i].second));
        lua_setfield(L, -2, "hash");
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
    return 1;
}
int w_clearArea(lua_State* L) {
    const float r = float(luaL_optnumber(L, 1, 100));
    const int what = int(luaL_optinteger(L, 2, 0));
    lua_pushinteger(L, world::clearAround(r < 1.f ? 1.f : r, what < 0 || what > 2 ? 0 : what));
    return 1;
}

void reg(lua_State* L, const char* table, const luaL_Reg* fns) {
    lua_getglobal(L, table);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setglobal(L, table);
    }
    luaL_setfuncs(L, fns, 0);
    lua_pop(L, 1);
}

int entityEq(lua_State* L) {
    auto* a = static_cast<Entity*>(luaL_testudata(L, 1, kEntityMt));
    auto* b = static_cast<Entity*>(luaL_testudata(L, 2, kEntityMt));
    lua_pushboolean(L, a && b && *a == *b);
    return 1;
}
int entityStr(lua_State* L) {
    auto* e = static_cast<Entity*>(luaL_checkudata(L, 1, kEntityMt));
    lua_pushfstring(L, "Entity(%s)", util::fmt("%016llX:%016llX", (unsigned long long)e->a, (unsigned long long)e->b).c_str());
    return 1;
}

// Never open the full debug library. Even a read can leak a private closure or a mutable table.
int debugLevel(lua_State* L, int arg) {
    const lua_Integer level = luaL_checkinteger(L, arg);
    if (level < 0 || level > 1000000) return luaL_argerror(L, arg, "invalid stack level");
    return int(level);
}
int dbg_traceback(lua_State* L) {
    const char* msg = luaL_optstring(L, 1, nullptr);
    const int level = lua_isnoneornil(L, 2) ? 1 : debugLevel(L, 2);
    luaL_traceback(L, L, msg, level);
    return 1;
}
int dbg_getinfo(lua_State* L) {
    lua_Debug ar{};
    size_t len;
    const char* what = luaL_optlstring(L, 2, "Slnut", &len);
    if (len > 16 || strspn(what, "Slnut") != len) return luaL_argerror(L, 2, "expected S, l, n, u or t");
    if (lua_isfunction(L, 1)) {
        lua_pushvalue(L, 1);
        lua_getinfo(L, ">Slnut", &ar);
    } else {
        if (!lua_getstack(L, debugLevel(L, 1), &ar)) return lua_pushnil(L), 1;
        lua_getinfo(L, "Slnut", &ar);
    }
    lua_newtable(L);
    const auto str = [&](const char* key, const char* value) { lua_pushstring(L, value); lua_setfield(L, -2, key); };
    const auto num = [&](const char* key, int value) { lua_pushinteger(L, value); lua_setfield(L, -2, key); };
    if (strchr(what, 'S')) {
        lua_pushlstring(L, ar.source, ar.srclen);
        lua_setfield(L, -2, "source");
        str("short_src", ar.short_src);
        str("what", ar.what);
        num("linedefined", ar.linedefined);
        num("lastlinedefined", ar.lastlinedefined);
    }
    if (strchr(what, 'l')) num("currentline", ar.currentline);
    if (strchr(what, 'n')) {
        str("name", ar.name);
        str("namewhat", ar.namewhat);
    }
    if (strchr(what, 'u')) {
        num("nups", ar.nups);
        num("nparams", ar.nparams);
        lua_pushboolean(L, ar.isvararg);
        lua_setfield(L, -2, "isvararg");
    }
    if (strchr(what, 't')) {
        lua_pushboolean(L, ar.istailcall);
        lua_setfield(L, -2, "istailcall");
    }
    return 1;
}
int dbg_getlocal(lua_State* L) {
    const int level = debugLevel(L, 1);
    const lua_Integer index = luaL_checkinteger(L, 2);
    if (index < 1 || index > 255) return luaL_argerror(L, 2, "expected a local index from 1 to 255");
    lua_Debug ar{};
    if (!lua_getstack(L, level, &ar)) return lua_pushnil(L), 1;
    lua_getinfo(L, "S", &ar);
    if (!strcmp(ar.what, "C") || !strcmp(ar.source, "=prelude")) return lua_pushnil(L), 1;
    const char* name = lua_getlocal(L, &ar, int(index));
    if (!name || name[0] == '(') return lua_pushnil(L), 1;  // no temporaries
    if (!lua_isstring(L, -1) && !lua_isboolean(L, -1) && !lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_pushnil(L);
    }
    lua_pushstring(L, name);
    lua_insert(L, -2);
    return 2;
}

lua_State* makeState(Script& s) {
    lua_State* L = luaL_newstate();
    if (!L) return nullptr;
    {
        util::Ini settings;
        settings.load(util::dataDir() + L"settings.ini");
        s.unrestricted = settings.geti("lua_unrestricted", 0) != 0;
    }
    *static_cast<Script**>(lua_getextraspace(L)) = &s;
    static const luaL_Reg libs[] = {{LUA_GNAME, luaopen_base}, {LUA_LOADLIBNAME, luaopen_package}, {LUA_COLIBNAME, luaopen_coroutine},
                                    {LUA_TABLIBNAME, luaopen_table}, {LUA_IOLIBNAME, luaopen_io}, {LUA_OSLIBNAME, luaopen_os},
                                    {LUA_STRLIBNAME, luaopen_string}, {LUA_MATHLIBNAME, luaopen_math}, {LUA_UTF8LIBNAME, luaopen_utf8}};
    for (const luaL_Reg& l : libs) {
        luaL_requiref(L, l.name, l.func, 1);
        lua_pop(L, 1);
    }
    // require finds modules in Kerosene\lua and Kerosene\scripts\lib.
    lua_getglobal(L, "package");
    const std::string dir = util::toUtf8(util::dataDir());
    lua_pushstring(L, (dir + "lua\\?.lua;" + dir + "scripts\\lib\\?.lua").c_str());
    lua_setfield(L, -2, "path");
    lua_pop(L, 1);

    // Entities: weak cache, metatable.
    lua_newtable(L);
    lua_newtable(L);
    lua_pushstring(L, "v");
    lua_setfield(L, -2, "__mode");
    lua_setmetatable(L, -2);
    lua_setfield(L, LUA_REGISTRYINDEX, "Kerosene.entities");
    luaL_newmetatable(L, kEntityMt);
    lua_pushcfunction(L, entityEq);
    lua_setfield(L, -2, "__eq");
    lua_pushcfunction(L, entityStr);
    lua_setfield(L, -2, "__tostring");
    lua_pop(L, 1);

    static const luaL_Reg utilFns[] = {{"toast", u_toast}, {"log", u_log}, {"joaat", u_joaat}, {"model_key", u_modelKey},
                                       {"current_time_millis", u_millis}, {"seconds", u_seconds}, {"on_stop", u_onStop},
                                       {"stop_script", u_stopScript}, {"create_thread", u_createThread},
                                       {"require_natives", u_requireNatives}, {"native", u_native}, {"ground_z", u_groundZ},
                                       {"script_name", u_scriptName}, {"models", u_models}, {"is_ped_model", u_isPedModel},
                                       {"is_vehicle_model", u_isVehicleModel}, {"waypoint", u_waypoint},
                                       {"native_info", u_nativeInfo}, {"is_key_down", u_keyDown},
                                       {"is_key_just_pressed", u_keyPressed}, {"share", u_share}, {"shared", u_shared},
                                       {"expose", u_expose}, {"call", u_call}, {"is_script_running", u_isScriptRunning},
                                       {"get_frame_time", u_frameTime}, {"register_hotkey", u_registerHotkey},
                                       {"remove_hotkey", u_removeHotkey}, {"on_event", u_onEvent},
                                       {"remove_event", u_removeEvent}, {nullptr, nullptr}};
    static const luaL_Reg menuFns[] = {{"my_root", mn_root}, {"category", mn_category},
                                       {"list", mn_list}, {"action", mn_action}, {"toggle", mn_toggle},
                                       {"slider", mn_slider}, {"slider_float", mn_sliderFloat}, {"list_select", mn_listSelect},
                                       {"text_input", mn_textInput}, {"divider", mn_divider}, {"readonly", mn_readonly},
                                       {"get_value", mn_getValue}, {"set_value", mn_setValue}, {"set_menu_name", mn_setName},
                                       {"set_help_text", mn_setHelp}, {"set_visible", mn_setVisible}, {"delete", mn_delete},
                                       {"is_open", mn_isOpen}, {"colour", mn_colour}, {"color", mn_colour},
                                       {"ref_by_path", mn_refByPath}, {"trigger", mn_trigger},
                                       {"persist", mn_persist}, {"set_hotkey", mn_setHotkey}, {"get_hotkey", mn_getHotkey},
                                       {nullptr, nullptr}};
    static const luaL_Reg playerFns[] = {{"user", p_user}, {"user_ped", p_userPed}, {nullptr, nullptr}};
    static const luaL_Reg entityFns[] = {{"get_user_vehicle_as_handle", e_userVehicle}, {"exists", e_exists}, {"is_ped", e_isPed},
                                         {"get_position", e_position}, {"get_heading", e_heading}, {"get_offset", e_offset},
                                         {"get_model", e_model}, {"delete", e_delete}, {"teleport", e_teleport},
                                         {"get_all_vehicles_as_handles", e_nearbyVehicles}, {"get_all_peds_as_handles", e_nearbyPeds},
                                         {"nearby_vehicles", e_nearbyVehicles}, {"nearby_peds", e_nearbyPeds},
                                         {"set_no_longer_needed", e_noLongerNeeded}, {"is_vehicle", e_isVehicle},
                                         {"get_speed", e_speed}, {"get_velocity", e_velocity}, {"set_velocity", e_setVelocity},
                                         {"set_heading", e_setHeading}, {"get_health", e_health}, {"set_health", e_setHealth},
                                         {"freeze", e_freeze}, {"set_invincible", e_setInvincible},
                                         {"apply_force", e_applyForce}, {nullptr, nullptr}};
    static const luaL_Reg memoryFns[] = {{"alloc", m_alloc}, {"free", m_free}, {"read_byte", m_readByte}, {"read_int", m_readInt},
                                         {"read_long", m_readLong}, {"read_float", m_readFloat}, {"read_entity", m_readEntity},
                                         {"read_vector3", m_readV3}, {"write_byte", m_writeByte}, {"write_int", m_writeInt},
                                         {"write_long", m_writeLong}, {"write_float", m_writeFloat},
                                         {"write_vector3", m_writeV3}, {"alloc_int", m_allocInt}, {"read_string", m_readString},
                                         {"write_string", m_writeString}, {nullptr, nullptr}};
    static const luaL_Reg directxFns[] = {{"draw_text", dx_text}, {"draw_rect", dx_rect}, {"world_to_screen", dx_worldToScreen},
                                          {"aspect_ratio", dx_aspect}, {"create_texture", dx_createTexture},
                                          {"draw_texture", dx_drawTexture}, {nullptr, nullptr}};
    static const luaL_Reg fsFns[] = {{"scripts_dir", fs_scriptsDir}, {"store_dir", fs_storeDir}, {"resources_dir", fs_resourcesDir},
                                     {"exists", fs_exists}, {"is_dir", fs_isDir}, {"mkdirs", fs_mkdirs}, {"mkdir", fs_mkdirs},
                                     {"list_files", fs_listFiles}, {nullptr, nullptr}};
    static const luaL_Reg debugFns[] = {{"traceback", dbg_traceback}, {"getinfo", dbg_getinfo},
                                        {"getlocal", dbg_getlocal}, {nullptr, nullptr}};
    static const luaL_Reg pedFns[] = {{"hire_bodyguard", pk_hireBodyguard}, {"bodyguards", pk_bodyguards}, {"ally", pk_ally},
                                      {"is_human", pk_isHuman}, {"combat_style", pk_combatStyle}, {"fight", pk_fight},
                                      {"in_combat_with", pk_inCombatWith}, {"ignore_events", pk_ignoreEvents},
                                      {"clear_tasks", pk_clearTasks}, {"put_in_vehicle", pk_putInVehicle},
                                      {"vehicle_of", pk_vehicleOf}, {"drive_to", pk_driveTo}, {"drive_wander", pk_driveWander},
                                      {"drive_after", pk_driveAfter}, {"play_random_animation", pk_playRandomAnimation},
                                      {"weapon_kits", pk_weaponKits}, {"weapon_categories", pk_weaponCategories},
                                      {"weapons_in", pk_weaponsIn},
                                      {nullptr, nullptr}};
    static const luaL_Reg worldFns[] = {{"clear_area", w_clearArea}, {nullptr, nullptr}};
    reg(L, "peds", pedFns);
    reg(L, "world", worldFns);
    reg(L, "debug", debugFns);
    reg(L, "util", utilFns);
    reg(L, "menu", menuFns);
    reg(L, "players", playerFns);
    reg(L, "entities", entityFns);
    reg(L, "memory", memoryFns);
    reg(L, "directx", directxFns);
    reg(L, "filesystem", fsFns);
    lua_getglobal(L, "util");
    lua_pushinteger(L, kApiVersion);
    lua_setfield(L, -2, "api_version");
    lua_pushstring(L, KEROSENE_NAME " " KEROSENE_VERSION_STRING);
    lua_setfield(L, -2, "version");
    lua_pop(L, 1);

    // The prelude gets the private core (_K is never a global).
    if (luaL_loadbuffer(L, kPrelude, strlen(kPrelude), "=prelude") != LUA_OK) {
        util::log("lua: prelude: %s", lua_tostring(L, -1));
        lua_close(L);
        return nullptr;
    }
    lua_newtable(L);
    static const luaL_Reg core[] = {{"job", k_job}, {"spawn_ped", k_spawnPed}, {"spawn_vehicle", k_spawnVehicle},
                                    {"arm_ped", k_armPed}, {"safe_path", k_safePath}, {nullptr, nullptr}};
    luaL_setfuncs(L, core, 0);
    lua_pushboolean(L, s.unrestricted);
    lua_setfield(L, -2, "unrestricted");
    luaL_newmetatable(L, kV3Mt);
    lua_setfield(L, -2, "v3mt");
    if (lua_pcall(L, 1, 0, 0) != LUA_OK) {
        util::log("lua: prelude: %s", lua_tostring(L, -1));
        lua_close(L);
        return nullptr;
    }
    return L;
}

// ---- start and stop --------------------------------------------------------------------------------------------
void saveRunning() {
    std::string text = "# splitpath-kerosene: Lua scripts that were running, started again at load\r\n";
    for (auto& s : g_scripts)
        if (s->running) text += s->name + "\r\n";
    util::writeFile(runningFile(), text);
}

void releasePages(Script& s) {
    // Drop menu pointers before freeing rows. Rebuild visible pages at the end of the tick.
    if (s.hotkeyUi >= 0) {
        ui::get(s.hotkeyUi).items.clear();
        g_released.push_back(s.hotkeyUi);
    }
    for (Page& pg : s.pages) {
        ui::get(pg.ui).items.clear();
        if (pg.category) continue;
        g_uiOwner.erase(pg.ui);
        g_freeUi.push_back(pg.ui);
        g_released.push_back(pg.ui);
    }
    s.pages.clear();
}

bool start(Script& s) {
    if (s.running || g_unloaded) return s.running;
    s.lastError.clear();
    std::string code;
    if (!readAll(s.path, &code)) {
        s.lastError = "can't read the file";
        s.on = false;
        return false;
    }
    s.L = makeState(s);
    if (!s.L) {
        s.lastError = "couldn't start Lua";
        s.on = false;
        return false;
    }
    ++s.gen;
    s.running = true;
    s.stopAsked = false;
    s.nativesLoaded = false;
    s.hotkeys.clear();
    s.exports.clear();
    s.cpuFrame = s.cpuAvg = s.cpuPeak = 0;
    s.state = util::Ini{};
    s.state.load(stateFile(s));
    s.stateSaved = stateSignature(s.state);
    s.stateCheckAt = 0;
    newPage(s, s.name);
    s.mainLoaded = false;
    if (luaL_loadbuffer(s.L, code.data(), code.size(), ("@" + s.name + ".lua").c_str()) != LUA_OK) {
        scriptError(s, s.L, "loading");
        lua_pop(s.L, 1);
        s.stopAsked = true;
    } else {
        spawnThread(s, s.L, 0, true);
        s.mainLoaded = true;
        scriptEvent(s, Event::Started);
    }
    s.on = true;
    util::log("lua %s: started", s.name.c_str());
    g_listDirty = true;
    saveRunning();
    return true;
}

void stop(Script& s, bool remember = true) {
    if (!s.running) return;
    lua_State* L = s.L;
    // on_stop handlers run to the end now: they can't wait (util.yield in one is an error).
    g_resumeAt = util::now();
    lua_sethook(L, runaway, LUA_MASKCOUNT, 20000);
    s.busy = true;
    for (int ref : s.stopFns) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
        if (lua_pcall(L, 0, 0, 0) != LUA_OK) {
            util::log("lua %s: error in on_stop: %s", s.name.c_str(), lua_tostring(L, -1) ? lua_tostring(L, -1) : "?");
            lua_pop(L, 1);
        }
    }
    s.busy = false;
    saveState(s);
    s.stopFns.clear();
    s.handlers.clear();
    s.textures.clear();
    s.threads.clear();
    s.hotkeys.clear();
    s.exports.clear();
    for (auto it = g_shared.begin(); it != g_shared.end();)
        it = it->second.owner == &s ? g_shared.erase(it) : std::next(it);
    lua_close(L);
    s.L = nullptr;
    for (void* p : s.blocks) free(p);
    s.blocks.clear();
    s.running = false;
    s.on = false;
    ++s.gen;
    releasePages(s);
    util::log("lua %s: stopped", s.name.c_str());
    g_listDirty = true;
    if (s.mainLoaded) scriptEvent(s, Event::Stopped);
    if (remember) saveRunning();
}

void scan() {
    for (auto& s : g_scripts) s->present = false;
    WIN32_FIND_DATAW fd;
    const std::wstring dir = scriptsDir();
    HANDLE h = FindFirstFileW((dir + L"*.lua").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            std::wstring file = fd.cFileName;
            std::string name = util::toUtf8(file.substr(0, file.size() - 4));
            Script* found = nullptr;
            for (auto& s : g_scripts)
                if (icmp(s->name.c_str(), name.c_str()) == 0) found = s.get();
            if (!found) {
                g_scripts.push_back(std::make_unique<Script>());
                found = g_scripts.back().get();
                found->name = name;
            }
            found->path = dir + file;
            found->present = true;
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(g_scripts.begin(), g_scripts.end(), [](const auto& a, const auto& b) { return icmp(a->name.c_str(), b->name.c_str()) < 0; });
}

// Hotkeys pressed this frame: util.register_hotkey ones, and actions and toggles with a key (the script's or yours).
void fireHotkeys(Script& s) {
    for (size_t k = 0; k < s.hotkeys.size(); ++k)
        if (comboPressed(s.hotkeys[k].combo)) callback0(&s, s.gen, s.hotkeys[k].fn);
    for (Page& pg : s.pages)
        for (auto& up : pg.rows) {
            Row* r = up.get();
            if (r->removed || (r->kind != RowKind::Action && r->kind != RowKind::Toggle) || !comboPressed(rowCombo(*r))) continue;
            if (r->kind == RowKind::Toggle) {
                r->b = !r->b;
                s.dirty = true;
                util::toast("%s: %s", r->label.c_str(), r->b ? "On" : "Off");
            }
            if (r->kind == RowKind::Action) callback0(&s, s.gen, r->fn);
            else fireChange(&s, r);
        }
}

// Try an expression first so the console can show its value. Run statements in the same global environment.
void consoleLine(Script& s, const std::string& line) {
    if (line.empty()) return;
    if (line.size() > 256) return util::notify("Lua console: line too long");
    lua_State* L = s.L;
    const std::string expr = "return " + line;
    if (luaL_loadbufferx(L, expr.data(), expr.size(), "=console", "t") != LUA_OK) {
        lua_pop(L, 1);
        if (luaL_loadbufferx(L, line.data(), line.size(), "=console", "t") != LUA_OK) {
            scriptError(s, L, "console");
            lua_pop(L, 1);
            return;
        }
    }
    if (!spawnThread(s, L, 0)) return util::notify("Lua console: too many threads");
    s.threads.back().console = true;
}

// This runs after resume, outside the hook. Never run a script's __tostring here.
void consoleResult(const Script& s, lua_State* L, int n) {
    std::string text = n ? "" : "OK";
    for (int k = 0; k < n && k < 8; ++k) {
        const int i = k - n;
        if (k) text += ", ";
        if (lua_isstring(L, i)) {
            size_t len;
            const char* value = lua_tolstring(L, i, &len);
            text.append(value, std::min<size_t>(len, 256));
        } else if (lua_isboolean(L, i)) text += lua_toboolean(L, i) ? "true" : "false";
        else text += luaL_typename(L, i);
    }
    if (n > 8) text += ", ...";
    util::notify("Lua %s: %s", s.name.c_str(), text.c_str());
}

void runScript(Script& s, double now) {
    // A thread can finish after queuing its own replacement. Bound that chain even when each resume is short.
    size_t resumes = 0;
    for (size_t k = 0; k < s.threads.size() && s.running && !s.stopAsked && resumes < kMaxThreads;) {
        if (s.threads[k].wakeAt > now) {
            ++k;
            continue;
        }
        ++resumes;
        Thread t = s.threads[k];  // a copy: the thread may add threads (and move the vector)
        int nres = 0;
        g_resumeAt = util::now();
        const int st = lua_resume(t.th, s.L, t.nargs, &nres);
        if (!s.running) return;
        s.threads[k].nargs = 0;
        if (st == LUA_YIELD) {
            double wait = 0;
            if (nres >= 2 && lua_type(t.th, -nres) == LUA_TSTRING && strcmp(lua_tostring(t.th, -nres), "wait") == 0)
                wait = std::max(0.0, lua_tonumber(t.th, -nres + 1)) / 1000.0;
            lua_pop(t.th, nres);
            s.threads[k].wakeAt = now + wait;
            ++k;
            continue;
        }
        if (st != LUA_OK) {
            scriptError(s, t.th, t.main ? "the script" : t.console ? "console" : "a thread");
            if (t.main) s.stopAsked = true;
        } else if (t.console) consoleResult(s, t.th, nres);
        luaL_unref(s.L, LUA_REGISTRYINDEX, t.ref);
        s.threads.erase(s.threads.begin() + long(k));
    }
}

// A script's Hotkeys page: a key of yours for each of its actions and toggles (kept in its state file).
void rebuildHotkeys(Script* s, ui::Menu& m) {
    if (!s->running) {
        m.info("This script is stopped", "Switch it on again in Manage Scripts.");
        return;
    }
    const int gen = s->gen;
    bool any = false;
    for (Page& pg : s->pages)
        for (auto& up : pg.rows) {
            Row* r = up.get();
            if (r->removed || (r->kind != RowKind::Action && r->kind != RowKind::Toggle)) continue;
            any = true;
            const std::string label = pg.title == s->name ? r->label : pg.title + ": " + r->label;
            m.action(label, "Press this, then the key you want: F1-F12, Home, End, Page Up/Down, Delete, numpad * / - +, Scroll Lock "
                     "or Pause. Esc cancels. Right clears it." + std::string(r->hotkey.vk ? " The script's own key is " +
                     comboLabel(r->hotkey) + "." : ""), [s, gen, r] {
                ui::captureKey([s, gen, r](int vk) {
                    if (!s->running || s->gen != gen || !vk) return ui::refresh();
                    std::string who;
                    if (ui::reservedKey(vk, &who)) {
                        util::notify("%s is %s: pick another key", ui::keyName(vk).c_str(), who.c_str());
                        return ui::refresh();
                    }
                    for (int j = 0; j < int(ui::Hotkey::Count); ++j)
                        if (ui::hotkey(ui::Hotkey(j)) == vk) {
                            util::notify("%s is %s: pick another key", ui::keyName(vk).c_str(), ui::hotkeyLabel(ui::Hotkey(j)));
                            return ui::refresh();
                        }
                    r->userVk = vk;
                    s->state.set("hotkey." + r->key, ui::keyName(vk));
                    saveState(*s);
                    s->dirty = true;
                    ui::refresh();
                });
            }).val([r] {
                const Combo c = rowCombo(*r);
                return c.vk ? comboLabel(c) : std::string("None");
            }).right([s, gen, r] {
                if (!s->running || s->gen != gen) return;
                r->userVk = -1;
                s->state.set("hotkey." + r->key, "none");
                saveState(*s);
                s->dirty = true;
                ui::refresh();
            }, "Clear");
        }
    if (!any) m.info("Nothing to bind", "This script has no actions or toggles.");
    m.action("Reset To The Script's Keys", "Forgets the keys you set here.", [s, gen] {
        if (!s->running || s->gen != gen) return;
        auto& kv = s->state.kv;
        kv.erase(std::remove_if(kv.begin(), kv.end(), [](const auto& p) { return p.first.compare(0, 7, "hotkey.") == 0; }), kv.end());
        for (Page& pg : s->pages)
            for (auto& up : pg.rows) up->userVk = 0;
        saveState(*s);
        s->dirty = true;
        ui::refresh();
    });
}

bool hasRows(const Page& pg) {
    return std::any_of(pg.rows.begin(), pg.rows.end(), [](const auto& r) { return r->visible && !r->removed; });
}

void rebuildCategory(int id, ui::Menu& m) {
    for (auto& s : g_scripts)
        if (s->running)
            for (Page& pg : s->pages)
                if (pg.ui == id) appendRows(s.get(), pg, m);
    if (m.items.empty()) m.info("No features here", "Start a script in Manage Scripts.");
}

void rebuildNative(ui::Menu& m) {
    for (const Category& c : g_categories) {
        bool visible = false;
        for (const auto& s : g_scripts) {
            if (!s->running) continue;
            for (const Page& pg : s->pages)
                if (pg.ui == c.ui && hasRows(pg)) visible = true;
            if (visible) break;
        }
        if (visible) m.link(c.name, c.ui, "Features from running scripts.");
    }
    if (m.items.empty()) m.info("No active categories", "Start a script in Manage Scripts.");
}

// Lua Scripts > Reload Scripts: every running script loads again from its file, and a .lua file that wasn't in the
// folder before starts too. Scripts you stopped stay stopped.
void reloadScripts() {
    scan();
    int reloaded = 0, added = 0;
    for (auto& s : g_scripts) {
        const bool isNew = s->present && !s->offered;
        if (s->present) s->offered = true;
        if (s->running) {
            g_asks.push_back({s.get(), Ask::Reload});
            ++reloaded;
        } else if (isNew) {
            g_asks.push_back({s.get(), Ask::Start});
            util::log("lua: new script %s.lua started", s->name.c_str());
            ++added;
        }
    }
    util::notify("Lua: %d reloaded, %d new started", reloaded, added);
}

void openScriptsFolder() {
#ifdef _WIN32
    ShellExecuteW(nullptr, L"open", scriptsDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#endif
}

void rebuildList(ui::Menu& m) {
    m.link("Native Scripts", g_nativeId, "Browse features by category.")
        .link("Manage Scripts", g_manageId, "Start, stop or reload scripts, bind keys and open the console.");
    m.action("Reload Scripts", "Loads every running script again from its file and starts any new .lua file in the "
             "scripts folder, without restarting the game. Scripts you stopped stay stopped.", [] { reloadScripts(); });
    m.action("Open Scripts Folder", "Opens mods\\splitpath-kerosene\\scripts in Explorer.", [] { openScriptsFolder(); });
    for (const auto& s : g_scripts) {
        if (!s->running || s->pages.empty()) continue;
        const Page& root = s->pages.front();
        if (!hasRows(root) && std::any_of(s->pages.begin(), s->pages.end(), [](const Page& pg) { return pg.category; })) continue;
        m.link(root.title == s->name ? s->name + " Options" : root.title, root.ui, "The script's own page.");
    }
}

void rebuildManage(ui::Menu& m) {
    scan();
    m.info("Scripts Folder", "Put .lua files in mods\\splitpath-kerosene\\scripts, then come back to this page. docs\\LUA.md has the API.",
           [] { return std::string("splitpath-kerosene\\scripts"); });
    bool any = false;
    for (auto& up : g_scripts) {
        Script* s = up.get();
        if (!s->present && !s->running) continue;
        any = true;
        m.toggle(s->name, &s->on, "Runs " + s->name + ".lua. Running scripts start again next time.",
                 [s] { g_asks.push_back({s, s->on ? Ask::Start : Ask::Stop}); });
        if (s->running && !s->pages.empty()) {
            if (s->hotkeyUi < 0) {
                s->hotkeyUi = ui::create("Hotkeys");
                ui::get(s->hotkeyUi).rebuild = [s](ui::Menu& hm) { rebuildHotkeys(s, hm); };
            }
            ui::get(s->hotkeyUi).title = s->name + " Hotkeys";
            m.link("    Hotkeys", s->hotkeyUi, "Keys for the script's actions and toggles.");
            const int gen = s->gen;
            m.action("    Console", "Run a Lua expression or statement in this script. Results also go to ViceHook.log.", [s, gen] {
                if (!s->running || s->gen != gen) return;
                ui::textInput(s->name + " Console", "", [s, gen](const std::string& line) {
                    if (s->running && s->gen == gen) consoleLine(*s, line);
                }, true);
            });
            m.info("    Frame Time", "How long the script's Lua takes each frame (smoothed), and the recent worst. A few ms or more "
                   "costs frame rate.", [s] { return util::fmt("%.2f ms (peak %.2f)", s->cpuAvg, s->cpuPeak); });
        }
        if (!s->lastError.empty()) m.info("    Last Error", s->lastError, [s] { return s->lastError; });
    }
    if (!any) m.info("No scripts yet", "Put .lua files in mods\\splitpath-kerosene\\scripts.");
    m.action("Reload Running Scripts", "Stops each running script and starts it again from its file: for after you edit one.", [] {
        int n = 0;
        for (auto& s : g_scripts)
            if (s->running) {
                g_asks.push_back({s.get(), Ask::Reload});
                ++n;
            }
        util::notify("Lua: %d script(s) reloaded", n);
    });
    m.action("Stop All Scripts", "Stops every running script.", [] {
        for (auto& s : g_scripts)
            if (s->running) g_asks.push_back({s.get(), Ask::Stop});
    });
    m.action("Open Scripts Folder", "Opens mods\\splitpath-kerosene\\scripts in Explorer.", [] { openScriptsFolder(); });
}

}  // namespace

void setRoot(const char* name, int page) { g_roots.emplace_back(name, page); }

int buildMenu() {
    g_listId = ui::create("Lua Scripts");
    ui::get(g_listId).rebuild = rebuildList;
    g_nativeId = ui::create("Native Scripts");
    ui::get(g_nativeId).rebuild = rebuildNative;
    g_manageId = ui::create("Manage Scripts");
    ui::get(g_manageId).rebuild = rebuildManage;
    for (Category& c : g_categories) {
        c.ui = ui::create(c.name);
        ui::get(c.ui).rebuild = [id = c.ui](ui::Menu& m) { rebuildCategory(id, m); };
    }
    return g_listId;
}

void tick(double now) {
    if (g_unloaded) return;
    const auto asks = std::move(g_asks);
    g_asks.clear();
    for (const auto& a : asks) {
        if (a.second != Ask::Start) stop(*a.first, a.second == Ask::Stop);
        if (a.second != Ask::Stop) {
            scan();
            start(*a.first);
        }
    }
    if (!g_autoStarted && game::me().valid()) {
        g_autoStarted = true;
        scan();
        for (auto& s : g_scripts)
            if (s->present) s->offered = true;
        // The first time, with no list yet: the scripts splitpath-kerosene ships that are meant to be on. A bundled script
        // added in a later version (scripts\bundled.txt doesn't list it yet) starts once too, so an update brings it in.
        static const char* const kBundled[] = {"vehicle_theft", "utilities", "simple_trainer", "duel", "increased_mass",
                                               "police_traffic", "vehicle_controls", "powers",
                                               "area_effects", "emergency_services"};
        std::vector<std::string> lines = util::readLines(runningFile());
        if (!util::fileExists(runningFile())) lines.clear();
        const std::wstring bundledFile = scriptsDir() + L"bundled.txt";
        std::vector<std::string> known = util::readLines(bundledFile);
        if (!util::fileExists(runningFile())) known.clear();  // nothing chosen yet: all of them
        else if (!util::fileExists(bundledFile)) known = {"vehicle_theft", "utilities"};  // from before the fork's features became scripts
        std::string knownText = "# splitpath-kerosene: bundled scripts already offered once (a new one starts the first time)\r\n";
        for (const char* b : kBundled) {
            knownText += std::string(b) + "\r\n";
            bool seen = false;
            for (const std::string& k : known)
                if (icmp(util::trim(k).c_str(), b) == 0) seen = true;
            if (!seen && std::find(lines.begin(), lines.end(), std::string(b)) == lines.end()) lines.push_back(b);
        }
        util::writeFile(bundledFile, knownText);
        for (const std::string& line : lines) {
            const std::string name = util::trim(line);
            if (name.empty() || name[0] == '#') continue;
            for (auto& s : g_scripts)
                if (s->present && icmp(s->name.c_str(), name.c_str()) == 0) start(*s);
        }
    }
    pollEvents();
    const bool keysFree = !ui::textInputActive() && !ui::capturingKey();
    for (auto& up : g_scripts) {
        Script& s = *up;
        if (!s.running) continue;
        const double t0 = util::now();
        s.busy = true;
        if (keysFree) fireHotkeys(s);
        runScript(s, now);
        s.busy = false;
        s.cpuFrame += util::now() - t0;
        if (now >= s.stateCheckAt) {
            s.stateCheckAt = now + 0.5;
            saveState(s);
        }
        if (s.stopAsked) stop(s);
    }
    for (auto& up : g_scripts) {
        Script& s = *up;
        const double ms = s.cpuFrame * 1000.0;
        s.cpuFrame = 0;
        if (!s.running) continue;
        s.cpuAvg += (ms - s.cpuAvg) * 0.05;
        s.cpuPeak = std::max(ms, s.cpuPeak * 0.99);
    }
    // Pages that changed: the one on screen is rebuilt now, the rest when they are opened.
    const int cur = ui::currentMenu();
    auto own = g_uiOwner.find(cur);
    const bool released = std::find(g_released.begin(), g_released.end(), cur) != g_released.end();
    bool refresh = released || (own != g_uiOwner.end() && own->second.first->dirty);
    bool shared = cur == g_listId || cur == g_nativeId;
    for (const Category& c : g_categories)
        if (cur == c.ui) shared = true;
    if (g_listDirty && (shared || cur == g_manageId)) refresh = true;
    for (const auto& s : g_scripts)
        if (s->dirty && (shared || (cur >= 0 && cur == s->hotkeyUi))) refresh = true;
    if (refresh) ui::refresh();
    for (auto& s : g_scripts) s->dirty = false;
    g_listDirty = false;
    g_released.clear();
}

void stopAll(bool remember) {
    for (auto& s : g_scripts) stop(*s, remember);
}

}  // namespace luaapi
