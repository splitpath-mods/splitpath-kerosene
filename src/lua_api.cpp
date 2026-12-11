// Kerosene - Lua scripts (lua_api.cpp): runs mods\Kerosene\scripts\*.lua in story mode.
//
// Each script gets its own Lua 5.4 state (third_party/lua, compiled as C++ so a Lua error unwinds like an exception).
// Everything a script does runs as Lua coroutines on the UI fiber, resumed by luaapi::tick once a frame:
// util.yield(ms) gives the frame back, and spawning (which waits for the game) goes to the worker fiber as a job
// while the coroutine waits for it. A coroutine that runs 2 s without yielding is stopped, so a script can't hang
// the game.
//
// The API follows the shape of Stand's Lua API (menu, util, entities, players, memory, v3), so scripts written for
// it read alike, but it is Kerosene's own and offline only: there are no players other than you. The natives are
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
constexpr int kApiVersion = 2;  // util.api_version: 2 = directx, filesystem, keys, entity helpers, native_info, sandbox
const char* const kEntityMt = "Kerosene.Entity";
const char* const kV3Mt = "Kerosene.v3";

enum class RowKind : uint8_t { Action, Toggle, Int, Float, List, Link, Divider, Readonly, Text };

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
    int page = -1;                    // Link: the page it opens
    bool visible = true, removed = false;
};

struct Page {
    std::string title;
    int ui = -1;
    std::vector<std::unique_ptr<Row>> rows;
};

struct Thread {
    lua_State* th = nullptr;
    int ref = LUA_NOREF;
    double wakeAt = 0;
    int nargs = 0;       // arguments waiting on its stack for the first resume
    bool main = false;   // the script's main chunk: an error there stops the script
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
    bool nativesLoaded = false;
};

struct JobResult {
    bool done = false, ok = false;
    Entity e;
};

std::deque<std::unique_ptr<Script>> g_scripts;  // never erased: menu rows point at them
std::deque<std::deque<Page>> g_graveyard;        // pages of stopped runs: rows stay valid while a menu still shows them
std::vector<int> g_freeUi;                       // ui pages to reuse
std::unordered_map<int, std::pair<Script*, int>> g_uiOwner;  // ui page -> (script, page index)
std::unordered_map<int, JobResult> g_jobs;
int g_nextJob = 1;
int g_listId = -1;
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
    const std::string kit = luaL_optstring(L, 2, "Random Gun");
    return postJob(L, "Lua: arm ped", [p, kit](Entity* out) {
        if (!game::exists(p)) return false;
        weapons::armNpc(p, weapons::npcKit(kit));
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
int keyArg(lua_State* L, int idx) {
    if (lua_type(L, idx) == LUA_TNUMBER) return int(lua_tointeger(L, idx));
    std::string k = luaL_checkstring(L, idx);
    for (char& c : k) c = char(toupper(static_cast<unsigned char>(c)));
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
    return luaL_argerror(L, idx, "a virtual-key code, a letter or digit, F1-F24, NUM0-NUM9 or a key name");
}
bool isMouse(int vk) { return vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON; }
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
bool g_unrestricted = false;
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
    if (g_unrestricted) return f;
    const std::wstring base = baseDir();
    const std::wstring root = base.substr(0, base.size() - 1);  // without the trailing backslash
    if (_wcsicmp(f.c_str(), root.c_str()) != 0 && _wcsnicmp(f.c_str(), base.c_str(), base.size()) != 0)
        luaL_error(L, "%s is outside the splitpath-kerosene folder (scripts can only use files in it)", util::toUtf8(f).c_str());
    return f;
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

// ---- menu --------------------------------------------------------------------------------------------------
// A reference is (page + 1) << 16 | (row + 1); row 0 is the page itself (menu.my_root()).
lua_Integer makeRef(int page, int row) { return (lua_Integer(page + 1) << 16) | lua_Integer(row + 1); }

Row* rowOf(Script& s, lua_Integer ref) {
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
    const int page = int(ref >> 16) - 1, row = int(ref & 0xFFFF) - 1;
    if (page >= 0 && page < int(s.pages.size()) && row == -1) return page;
    Row* r = rowOf(s, ref);
    if (!r || r->kind != RowKind::Link) luaL_argerror(L, idx, "a parent: menu.my_root() or a menu.list");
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

// parent, name, command names (ignored: there's no command box), help: the start of every menu.* row.
Row& addRow(lua_State* L, RowKind kind, lua_Integer* ref) {
    Script& s = *S(L);
    const int page = parentPage(L, 1);
    Page& pg = s.pages[size_t(page)];
    if (pg.rows.size() >= kMaxRows) luaL_error(L, "too many rows on one page (%d)", int(kMaxRows));
    pg.rows.push_back(std::make_unique<Row>());
    Row& r = *pg.rows.back();
    r.kind = kind;
    r.label = util::utf8Prefix(luaL_checkstring(L, 2), 80);
    r.desc = util::utf8Prefix(optString(L, 4), 400);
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
// menu.list(parent, name, cmds, help)
int mn_list(lua_State* L) {
    lua_Integer ref;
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
// menu.slider_float(parent, name, cmds, help, min, max, default, step, on_change(value)): hundredths, like Stand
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
    Row& r = addRow(L, RowKind::List, &ref);
    luaL_checktype(L, 5, LUA_TTABLE);
    const lua_Integer n = luaL_len(L, 5);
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
int mn_getValue(lua_State* L) {
    Row& r = checkRow(L, 1);
    switch (r.kind) {
    case RowKind::Toggle: lua_pushboolean(L, r.b); break;
    case RowKind::Int: lua_pushinteger(L, r.i); break;
    case RowKind::Float: lua_pushinteger(L, lua_Integer(std::lround(r.f * 100.f))); break;
    case RowKind::List: lua_pushinteger(L, r.values[size_t(r.i)]); break;
    case RowKind::Readonly: case RowKind::Text: lua_pushstring(L, r.text.c_str()); break;
    default: lua_pushnil(L); break;
    }
    return 1;
}
// menu.set_value(ref, value): a toggle that changes runs its on_change, like a press would.
int mn_setValue(lua_State* L) {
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
    default: break;
    }
    s->dirty = true;
    return 0;
}
// menu.set_menu_name(ref, name). On menu.my_root() it names the script's page (and its row in Lua Scripts).
int mn_setName(lua_State* L) {
    Script& s = *S(L);
    const lua_Integer ref = luaL_checkinteger(L, 1);
    const int page = int(ref >> 16) - 1;
    if ((ref & 0xFFFF) == 0 && page >= 0 && page < int(s.pages.size())) {
        Page& pg = s.pages[size_t(page)];
        pg.title = util::utf8Prefix(luaL_checkstring(L, 2), 80);
        ui::get(pg.ui).title = pg.title;
        g_listDirty = true;
        return 0;
    }
    Row& r = checkRow(L, 1);
    r.label = util::utf8Prefix(luaL_checkstring(L, 2), 80);
    if (r.kind == RowKind::Link) {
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

void rebuildPage(int uiId, ui::Menu& m) {
    auto own = g_uiOwner.find(uiId);
    if (own == g_uiOwner.end()) {
        m.info("This script is stopped", "Switch it on again in Lua Scripts.");
        return;
    }
    Script* s = own->second.first;
    const int gen = s->gen;
    Page& pg = s->pages[size_t(own->second.second)];
    for (auto& up : pg.rows) {
        Row* r = up.get();
        if (r->removed || !r->visible) continue;
        switch (r->kind) {
        case RowKind::Action:
            m.action(r->label, r->desc, [s, gen, r] { callback0(s, gen, r->fn); });
            break;
        case RowKind::Toggle:
            m.toggle(r->label, &r->b, r->desc, [s, gen, r] {
                callback(s, gen, r->fn, [r](lua_State* L) { lua_pushboolean(L, r->b); });
            });
            break;
        case RowKind::Int:
            m.integer(r->label, &r->i, r->imin, r->imax, r->istep, "%d", r->desc, [s, gen, r] {
                callback(s, gen, r->fn, [r](lua_State* L) { lua_pushinteger(L, r->i); });
            });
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
                    r->text = util::utf8Prefix(v, 120);
                    callback(s, gen, r->fn, [r](lua_State* L) { lua_pushstring(L, r->text.c_str()); });
                });
            }).val([r] { return r->text.empty() ? std::string("(empty)") : r->text; });
            break;
        }
    }
    if (pg.rows.empty()) m.info("(nothing here yet)", "This script hasn't added anything to this page.");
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

lua_State* makeState(Script& s) {
    lua_State* L = luaL_newstate();
    if (!L) return nullptr;
    {
        util::Ini settings;
        settings.load(util::dataDir() + L"settings.ini");
        g_unrestricted = settings.geti("lua_unrestricted", 0) != 0;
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
                                       {"is_key_just_pressed", u_keyPressed}, {nullptr, nullptr}};
    static const luaL_Reg menuFns[] = {{"my_root", mn_root}, {"list", mn_list}, {"action", mn_action}, {"toggle", mn_toggle},
                                       {"slider", mn_slider}, {"slider_float", mn_sliderFloat}, {"list_select", mn_listSelect},
                                       {"text_input", mn_textInput}, {"divider", mn_divider}, {"readonly", mn_readonly},
                                       {"get_value", mn_getValue}, {"set_value", mn_setValue}, {"set_menu_name", mn_setName},
                                       {"set_help_text", mn_setHelp}, {"set_visible", mn_setVisible}, {"delete", mn_delete},
                                       {"is_open", mn_isOpen}, {nullptr, nullptr}};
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
                                          {"aspect_ratio", dx_aspect}, {nullptr, nullptr}};
    static const luaL_Reg fsFns[] = {{"scripts_dir", fs_scriptsDir}, {"store_dir", fs_storeDir}, {"resources_dir", fs_resourcesDir},
                                     {"exists", fs_exists}, {"is_dir", fs_isDir}, {"mkdirs", fs_mkdirs}, {"mkdir", fs_mkdirs},
                                     {"list_files", fs_listFiles}, {nullptr, nullptr}};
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
    lua_pushboolean(L, g_unrestricted);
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
    for (Page& pg : s.pages) {
        g_uiOwner.erase(pg.ui);
        g_freeUi.push_back(pg.ui);
        g_released.push_back(pg.ui);
    }
    if (!s.pages.empty()) g_graveyard.push_back(std::move(s.pages));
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
    newPage(s, s.name);
    if (luaL_loadbuffer(s.L, code.data(), code.size(), ("@" + s.name + ".lua").c_str()) != LUA_OK) {
        scriptError(s, s.L, "loading");
        lua_pop(s.L, 1);
        s.stopAsked = true;
    } else {
        spawnThread(s, s.L, 0, true);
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
    for (int ref : s.stopFns) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
        if (lua_pcall(L, 0, 0, 0) != LUA_OK) {
            util::log("lua %s: error in on_stop: %s", s.name.c_str(), lua_tostring(L, -1) ? lua_tostring(L, -1) : "?");
            lua_pop(L, 1);
        }
    }
    s.stopFns.clear();
    s.threads.clear();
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

void runScript(Script& s, double now) {
    for (size_t k = 0; k < s.threads.size() && s.running && !s.stopAsked;) {
        if (s.threads[k].wakeAt > now) {
            ++k;
            continue;
        }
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
            scriptError(s, t.th, t.main ? "the script" : "a thread");
            if (t.main) s.stopAsked = true;
        }
        luaL_unref(s.L, LUA_REGISTRYINDEX, t.ref);
        s.threads.erase(s.threads.begin() + long(k));
    }
}

void rebuildList(ui::Menu& m) {
    scan();
    m.info("Scripts Folder", "Put .lua files in mods\\splitpath-kerosene\\scripts, then come back to this page. docs\\LUA.md has the API.",
           [] { return std::string("splitpath-kerosene\\scripts"); });
    bool any = false;
    for (auto& up : g_scripts) {
        Script* s = up.get();
        if (!s->present && !s->running) continue;
        any = true;
        m.toggle(s->name, &s->on, "Runs " + s->name + ".lua. Its options are on the page below it while it runs. Running scripts start again "
                 "the next time the game starts.", [s] { g_asks.push_back({s, s->on ? Ask::Start : Ask::Stop}); });
        if (s->running && !s->pages.empty())
            m.link("    " + (s->pages[0].title == s->name ? s->name + " Options" : s->pages[0].title), s->pages[0].ui, "The script's own page.");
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
    m.action("Open Scripts Folder", "Opens mods\\splitpath-kerosene\\scripts in Explorer.", [] {
#ifdef _WIN32
        ShellExecuteW(nullptr, L"open", scriptsDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#endif
    });
}

}  // namespace

int buildMenu() {
    g_listId = ui::create("Lua Scripts");
    ui::get(g_listId).rebuild = rebuildList;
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
        // The first time, with no list yet: the scripts Kerosene ships that are meant to be on.
        std::vector<std::string> lines = util::readLines(runningFile());
        if (!util::fileExists(runningFile())) lines = {"vehicle_theft"};
        for (const std::string& line : lines) {
            const std::string name = util::trim(line);
            if (name.empty() || name[0] == '#') continue;
            for (auto& s : g_scripts)
                if (s->present && icmp(s->name.c_str(), name.c_str()) == 0) start(*s);
        }
    }
    for (auto& up : g_scripts) {
        Script& s = *up;
        if (!s.running) continue;
        runScript(s, now);
        if (s.stopAsked) stop(s);
    }
    // Pages that changed: the one on screen is rebuilt now, the rest when they are opened.
    const int cur = ui::currentMenu();
    auto own = g_uiOwner.find(cur);
    const bool released = std::find(g_released.begin(), g_released.end(), cur) != g_released.end();
    if (released || (own != g_uiOwner.end() && own->second.first->dirty) || (g_listDirty && cur == g_listId)) ui::refresh();
    for (auto& s : g_scripts) s->dirty = false;
    g_listDirty = false;
    g_released.clear();
}

void stopAll(bool remember) {
    for (auto& s : g_scripts) stop(*s, remember);
}

}  // namespace luaapi
