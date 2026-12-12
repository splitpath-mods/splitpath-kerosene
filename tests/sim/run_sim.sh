#!/bin/sh
# Runs splitpath-kerosene against a simulated game (Linux, g++). Needs: a ViceHook checkout (VICEHOOK=path),
# /tmp/veh_names.txt and /tmp/kits.txt (the vehicle / ped-kit name lists; see tools/_gen_default_lists.py).
set -e
cd "$(dirname "$0")"
VICEHOOK=${VICEHOOK:-../../../vicehook}
python3 gen_native_db.py "$VICEHOOK/data/natives-1794606036.json"
g++ -std=c++17 -O1 -w -Ishim -I"$VICEHOOK/sdk/inc" -I../../src sim.cpp addons_test.cpp bodyshape_test.cpp dump_test.cpp ../../src/*.cpp -x c++ ../../third_party/lua/*.c -x none -o sim
rm -rf run && mkdir -p run/mods/splitpath-kerosene && cp -r ../../data/* run/mods/splitpath-kerosene/
KEROSENE_SIM_ROOT="$PWD/run/" ./sim
# Remember Options (0.10.3): three sessions on one splitpath-kerosene folder.
rm -rf run_remember && mkdir -p run_remember/mods/splitpath-kerosene && cp -r ../../data/* run_remember/mods/splitpath-kerosene/
KEROSENE_SIM_ROOT="$PWD/run_remember/" KEROSENE_SIM_REMEMBER=1 ./sim
KEROSENE_SIM_ROOT="$PWD/run_remember/" KEROSENE_SIM_REMEMBER=2 ./sim
KEROSENE_SIM_ROOT="$PWD/run_remember/" KEROSENE_SIM_REMEMBER=3 ./sim
# Heat (0.10.3): fake police records in memory.
rm -rf run_heat && mkdir -p run_heat/mods/splitpath-kerosene && cp -r ../../data/* run_heat/mods/splitpath-kerosene/
KEROSENE_SIM_ROOT="$PWD/run_heat/" KEROSENE_SIM_HEAT=1 ./sim
# Fast Health Regeneration and Armour Vest (0.10.3).
rm -rf run_health && mkdir -p run_health/mods/splitpath-kerosene && cp -r ../../data/* run_health/mods/splitpath-kerosene/
KEROSENE_SIM_ROOT="$PWD/run_health/" KEROSENE_SIM_HEALTH=1 ./sim
# Super Jump (0.10.3).
rm -rf run_jump && mkdir -p run_jump/mods/splitpath-kerosene && cp -r ../../data/* run_jump/mods/splitpath-kerosene/
KEROSENE_SIM_ROOT="$PWD/run_jump/" KEROSENE_SIM_JUMP=1 ./sim
# Auto Drive and the 0.10.3 hotkeys.
rm -rf run_drive && mkdir -p run_drive/mods/splitpath-kerosene && cp -r ../../data/* run_drive/mods/splitpath-kerosene/
KEROSENE_SIM_ROOT="$PWD/run_drive/" KEROSENE_SIM_DRIVE=1 ./sim
# NEW tags (0.10.3): two sessions.
rm -rf run_new && mkdir -p run_new/mods/splitpath-kerosene && cp -r ../../data/* run_new/mods/splitpath-kerosene/
KEROSENE_SIM_ROOT="$PWD/run_new/" KEROSENE_SIM_NEW=1 ./sim
KEROSENE_SIM_ROOT="$PWD/run_new/" KEROSENE_SIM_NEW=2 ./sim
# Grip (0.10.3).
rm -rf run_grip && mkdir -p run_grip/mods/splitpath-kerosene && cp -r ../../data/* run_grip/mods/splitpath-kerosene/
KEROSENE_SIM_ROOT="$PWD/run_grip/" KEROSENE_SIM_GRIP=1 ./sim
# Vehicle Jump (0.10.3).
rm -rf run_vjump && mkdir -p run_vjump/mods/splitpath-kerosene && cp -r ../../data/* run_vjump/mods/splitpath-kerosene/
KEROSENE_SIM_ROOT="$PWD/run_vjump/" KEROSENE_SIM_VJUMP=1 ./sim
# Pad combos for every hotkey (0.11.0): two sessions.
rm -rf run_padkeys && mkdir -p run_padkeys/mods/splitpath-kerosene && cp -r ../../data/* run_padkeys/mods/splitpath-kerosene/
KEROSENE_SIM_ROOT="$PWD/run_padkeys/" KEROSENE_SIM_PADKEYS=1 ./sim
KEROSENE_SIM_ROOT="$PWD/run_padkeys/" KEROSENE_SIM_PADKEYS=2 ./sim
# Key Bindings and Reload Plugins (0.11.0, Gamen0ut's #109): two sessions.
rm -rf run_keybinds && mkdir -p run_keybinds/mods/splitpath-kerosene && cp -r ../../data/* run_keybinds/mods/splitpath-kerosene/
KEROSENE_SIM_ROOT="$PWD/run_keybinds/" KEROSENE_SIM_KEYBINDS=1 ./sim
KEROSENE_SIM_ROOT="$PWD/run_keybinds/" KEROSENE_SIM_KEYBINDS=2 ./sim
# The update check (0.11.0): what the servers answer, and what the menu does with it.
for m in newer:v99.0.0-alpha same:v0.11.0-alpha older:v0.10.2-alpha none: junk:latest off:v99.0.0-alpha; do
  rm -rf run_update && mkdir -p run_update/mods/splitpath-kerosene && cp -r ../../data/* run_update/mods/splitpath-kerosene/
  KEROSENE_SIM_ROOT="$PWD/run_update/" KEROSENE_SIM_UPDATE="${m%%:*}" KEROSENE_SIM_LATEST="${m#*:}" ./sim
done
