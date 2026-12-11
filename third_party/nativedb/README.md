# GTA VI NativeDB (CC BY 4.0)

`native_table_full.json` is the GTA VI NativeDB from [ScriptHook VI](https://github.com/modpapi/scripthook-vi)
(`nativedb/db/1794606036/native_table_full.json`, commit `9063e83`, 2026-12-11), licensed under
[CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) (`LICENSE`). It is included unchanged.

`tools/gen_lua_natives.py` makes `data/lua/natives.lua` (the Lua scripts' natives) and `data/lua/types/natives.lua`
(editor annotations) from it. Changed: turned into Lua bindings and LuaLS annotations. Names, ids, argument types and
confidence come from the database. This copy is newer than the one the ViceHook SDK's `natives.h` was made from, and
names 205 more natives. The old `_0x<id>` names of those natives stay as aliases in `natives.lua`.

The licence covers only the rights its contributors hold in the database. It grants nothing over GTA VI or other
Rockstar Games / Take-Two material or trademarks.
