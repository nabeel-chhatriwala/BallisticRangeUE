# Campaign and map checks

**Use a disposable development copy with its own Saved folder.** The boot scenario completes a test mission and writes the copy's campaign save. The round trip resets campaign progress in that copy. The Unreal tests under `BR.Campaign` check save recovery with temporary files and verify that preload paths resolve to the expected assets and animation class.

The examples use the project's WSL `br-test` helper from the project root. Set `area` to the name of the compiled test copy and `out` to its output directory. The runner expands `@OUT@` in screenshot paths. Keep normal pausing enabled for the menu tests.

For the kit test, place `Tools/Tests/KitTest.json` in the disposable copy's `Config/BRData/Maps/` directory if it has no KitTest profile. This keeps the range scene from spawning on the building test map. For the reduced scene tested below, set `freeHumans` to `null` in the copy's Range_Main profile. The full scene can use the runner's normal memory reservation with `-BRLabDrop` omitted.

```bash
tests="$PWD/Tools/Tests"
render=(--render --lab --res 960x540 --est 9.5 --mem-cap 9)
br-test "$area" --automation BR.Campaign --tag campaign-automation
ui="-BRMenu=Main -UseFixedTimeStep -FPS=60 -BRWarmup=0"
br-test "$area" "${render[@]}" --map /Game/Maps/Campaign/_Test/Campaign_Test \
  --extra "$ui -BRLabDrop=Range_W3Hero -ini:Engine:[SystemSettings]:t.MaxFPS=30" \
  --script "$tests/campaign_menu_return.txt" --tag menu-return
ui="$ui -BRLabDrop=Range_W3Hero,Range_Structures"
br-test "$area" "${render[@]}" --map /Game/Maps/Range_Main \
  --extra "$ui -BRMission=_test_map_home" --script "$tests/campaign_boot.txt" --tag boot
br-test "$area" "${render[@]}" --map /Game/Maps/Range_Main \
  --extra "$ui -BRMission=_qa_missing" --script "$tests/campaign_start_overlap.txt" --tag overlap
br-test "$area" "${render[@]}" --map /Game/Maps/Range_Main \
  --extra "$ui -BRMission=_test_map" --script "$tests/campaign_pause_after_load.txt" --tag arrival
python3 "$tests/check_campaign_flow.py" "$out/menu-return/game.log" "$out/boot/game.log" \
  --overlap "$out/overlap/game.log" --arrival "$out/arrival/game.log"

br-test "$area" "${render[@]}" --map /Game/Maps/Campaign/Town/Campaign_Town \
  --extra "-BRWarmup=0" --script "$tests/town_light.txt" --tag town
python3 "$tests/check_map.py" --town "$out/town/game.log"
br-test "$area" "${render[@]}" --map /Game/BRMaps/Kit/_Test/KitTest \
  --extra "-BRWarmup=0" --script "$tests/kit_bounds.txt" --tag kit
python3 "$tests/check_map.py" "$out/kit/game.log"
```

The arrival test presses Escape during loading and again after the mission is ready. It checks that the first press leaves loading alone, the mission clock starts with an empty spawn queue, and the second press opens Pause. On slow loads, look for `preload wait expired` before the mission starts. The five-second preload limit uses elapsed time while the mission clock is stopped.

The longer test below uses `-BRMenuNoPause` so the script can keep advancing while menus are open. It checks six transitions, two completions, an abort, a forced failure, a retry, the return to Main and 18 screenshots. It also checks for animation deserialization errors when characters reappear. Use the isolated copy above, because this script resets its progress.

```bash
br-test "$area" --render --lab --res 1280x720 --est 9.7 --mem-cap 9.4 --timeout 500 \
  --extra "$ui -BRMenuNoPause -NoVSync" --script "$tests/campaign_round_trip.txt" --tag round-trip
python3 "$tests/check_round_trip.py" "$out/round-trip/game.log"
```

In a running editor game, `br.map.CheckBounds` checks registered static meshes. The optional `Kit` argument loads additional building modules. Wait for mesh compilation to finish and repeat the scan if it reports pending work. An oversized or collapsed extent is a diagnostic signal. For Nanite-enabled kit meshes, `fast=1` identifies a saved fast-build setting and `nanite=0` identifies missing render data. Check the named mesh against its imported geometry and verify the derived data before editing the asset. A fresh rendered launch also checks for errors that only occur on the GPU path.

## Range checks

Use the same disposable copy with `freeHumans` set to `null` in its Range_Main profile. The following checks exercise actual player controls, timed hits, blood accumulation, reloads and blade contacts.

```bash
for test in weapon_handling blade_physics human_reactions blood_runoff; do
  br-test "$area" --headless --lab --tag "$test" --extra "-BRWarmup=0 -BRNoMenu -BRScriptWorld -NoVSync" \
    --script "Tools/Tests/$test.txt" || exit 1
  python3 "Tools/Tests/check_$test.py" "$out/$test/game.log" || exit 1
done
br-test "$area" --automation BR.Blood --tag blood-unit
```

Use `feel_view.txt` with the render runner to inspect the standing pose, reaction, ground, reload and model picker. The script uses only local model selection and status commands. To keep the WSL helper offline, set `autoStartBridge` to `false` in the disposable copy of `Config/BRData/ask.json`.
