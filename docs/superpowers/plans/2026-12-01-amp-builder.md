# Amp Builder Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** the user builds a one-channel amp from catalogue blocks in a new Builder page, fine-tunes parts on the Circuit page, saves it to a library and plays it like a factory amp.

**Architecture:** block variants (netlist fragment + SVG tile + metadata) live as embedded files; an engine-side builder turns an `AmpRecipe` into amp.json text plus stage netlists and loads it through the existing `loadAmpDef`; a validator gates every amp before it plays; the plugin holds 8 user slots at the end of the `amp` choice list, a Builder page and a library folder.

**Tech Stack:** C++20 (engine), JUCE 8 (plugin), Catch2, CMake/Ninja via `build.cmd`, Python 3.14 tools (`tools/`), nlohmann_json.

**Spec:** `docs/superpowers/specs/2026-11-30-amp-builder-design.md`

## Global Constraints

- Windows build: `.\build.cmd target <target>`; tests: `build\tests\sas_tests.exe "<test name>"` and `build\tests\sas_plugin_tests.exe "<test name>"`. Do not run the whole suite per task (slow); 5 NAM tests crash locally and are known (ctest ids 113, 129, 220, 222, 223).
- An embedded file is a C++ raw string: **each file must stay under 16000 bytes** (MSVC limit; `amps/CMakeLists.txt` aborts otherwise).
- One channel in v1; **1 to 5 gain stages**, each with its GAIN pot, mapped in order to `volume`, `volume2`, `clean_gain` and two new parameters `gain4`, `gain5` (added at the end of the layout, Task 9b; user decision 2026-12-01); stack knobs to `bass`, `middle`, `treble`; `master`, `presence`.
- **8 user slots** appended once at the end of the `amp` choice list ("User amp 1" .. "User amp 8"); factory amp entries keep their order; `kMaxAmps` is 128 (`PluginProcessor.h:545`).
- Never rename, remove or reuse a parameter id; choice lists only grow at the end (`docs/RELEASING.md`).
- Qualities Normal, High and Efficient only for user amps; Lite and Eco play in Normal with a note.
- The output tube is fixed by the power block; the global `tube` parameter does not apply; `wear` and `unit` apply.
- A user amp has a stable UUID `id`; the project copy and the library file link by that id.
- Part and node names use the block **instance id** as prefix (`G2_R3`), never the position; removing a block drops its edits.
- Validation knob positions: defaults plus every gain pot at 0.2, 0.5 and 0.8 with master 0.5 and tone knobs 0.5; every factory amp must pass the same check.
- Block variants are versioned; a saved recipe stores each block's variant version; old versions stay in the catalogue.
- Commit messages end with `Co-Authored-By: Claude Sonnet 5.5 <noreply@anthropic.com>`.

## Review Focus

1. A library file that is corrupt or names a block variant / version the plugin does not have: the amp must not load, the app must not crash, and the user sees why (Task 7).
2. A project opened on a machine where the library file does not exist: the project's embedded copy must open and sound the same (Task 10).
3. Five gain stages with every gain pot at 0.8 and master at 0.5: either validation passes with a stable amp or the builder refuses with a reason; never a squeal reaching the output (Task 5).
4. Removing a block that has component edits, then saving and reloading the project: other blocks keep their edits, the removed block's are gone, no edit lands on another part (Task 10).
5. The `amp` parameter index of every factory amp is the same before and after the user slots exist, so old projects and DAW automation keep their amp (Task 9).

## File Structure

| File | Responsibility |
|---|---|
| `blocks/<kind>/<variant>/{block.json,fragment.net,tile.svg}` | the catalogue data (new top-level folder, embedded by its own CMake like `amps/`) |
| `blocks/CMakeLists.txt`, `blocks/embedded_blocks.cpp`, `blocks/include/sas/embedded_blocks.h` | embeds the block files, exposes `embeddedBlockFiles()` |
| `engine/include/sas/amp_blocks.h`, `engine/src/amp_blocks.cpp` | `BlockCatalogue`: parses and indexes variants |
| `engine/include/sas/amp_builder.h`, `engine/src/amp_builder.cpp` | `AmpRecipe`, `buildAmp`, `loadBuiltAmp`; the drawing assembly `buildDrawings` |
| `engine/include/sas/amp_validate.h`, `engine/src/amp_validate.cpp` | `validateAmp`: stability, silence, hot input, level, probe scales |
| `engine/include/sas/amp_library.h`, `engine/src/amp_library.cpp` | recipe JSON, `AmpLibrary` (a folder of `.sasamp` files) |
| `tools/gen_block_tiles.py` | writes each variant's `tile.svg` from its fragment (reuses `circuits_hand.py` helpers) |
| `tools/amp_build_check.cpp` | `sas_amp_build_check`: builds recipes, validates, prints (used by the sweep and by hand) |
| `plugin/UserAmps.h/.cpp` | user slots, recipe state, background build + validation service |
| `plugin/BuilderPage.h/.cpp` | the Builder tab |
| `plugin/PluginProcessor.*`, `ProcessorState.cpp`, `PluginEditor.cpp`, `CircuitPage.cpp`, `AmpFace.cpp`, `I18n*.cpp` | integration points |
| `tests/test_amp_blocks.cpp`, `test_amp_builder.cpp`, `test_amp_validate.cpp`, `test_amp_library.cpp`; `tests/plugin_tests.cpp` | tests |

---

### Task 1: Block files, embedding and the catalogue loader

**Files:**
- Create: `blocks/CMakeLists.txt`, `blocks/include/sas/embedded_blocks.h`, `blocks/embedded_blocks.cpp`, `engine/include/sas/amp_blocks.h`, `engine/src/amp_blocks.cpp`, `tests/test_amp_blocks.cpp`, the first block folders (Task 3 fills them; this task adds `blocks/input/high` as the fixture)
- Modify: `CMakeLists.txt` (add_subdirectory blocks, link into `sas_engine`), `engine/CMakeLists.txt` (source list), `tests/CMakeLists.txt` (test file)

**Interfaces:**
- Produces:
```cpp
namespace sas {
struct BlockKnobDef { std::string role; };          // "gain" | "bass" | "middle" | "treble" | "master" | "presence"
struct BlockVariantDef {
    std::string kind, id, label;                    // kind: input | gain | follower | stack | master | pi | power
    int version = 1;
    std::string in, out;                            // node names of the fragment
    std::vector<BlockKnobDef> knobs;
    double supplyMilliamps = 0;
    std::string fragment, inputLoad, tileSvg;       // fragment.net, the linear load this block puts on the previous out node, tile.svg
};
class BlockCatalogue {
public:
    const BlockVariantDef* find(const std::string& kind, const std::string& id, int version) const;  // version 0 = latest
    std::vector<const BlockVariantDef*> variants(const std::string& kind) const;                     // latest versions only
    void add(BlockVariantDef v);
};
const BlockCatalogue& embeddedBlocks();
}
```
- `blocks/<kind>/<id>/` holds the files of version 1; a later version goes to `<id>@2/`. `block.json` keys: `label`, `version`, `in`, `out`, `knobs` (list of roles), `supply_ma`, `input_load` (file name or empty).

- [ ] **Step 1: Write the failing test** in `tests/test_amp_blocks.cpp`: `TEST_CASE("block catalogue loads the embedded variants")` asserts `embeddedBlocks().find("input","high",0) != nullptr`, `->in == "in"`, `->fragment` contains `"R "`, `find("input","nope",0) == nullptr`, `variants("input").size() >= 1`; `TEST_CASE("a fragment under 16000 bytes")` asserts every variant's text fields are below 16000 characters.
- [ ] **Step 2: Run it to see it fail** — `.\build.cmd target sas_tests` fails (no header).
- [ ] **Step 3: Implement** the embedding in `blocks/CMakeLists.txt` by copying the folder-glob pattern of `amps/CMakeLists.txt` (every `*/*/block.json` folder, every file in it, the 16000-byte guard) into a generated `embedded_block_files.cpp` returning `std::map<std::string, std::map<std::string,std::string>>` keyed `"<kind>/<id>[@v]"`; `amp_blocks.cpp` parses each `block.json` with nlohmann_json (a missing key throws with the key name, like `amp_def.cpp`).
- [ ] **Step 4: Run** `build\tests\sas_tests.exe "block catalogue*"` — expected PASS.
- [ ] **Step 5: Commit** `git add blocks engine tests CMakeLists.txt && git commit -m "feat: block catalogue embedding and loader"`.

### Task 2: Recipe and builder core (join, rename, stages, amp.json)

**Files:**
- Create: `engine/include/sas/amp_builder.h`, `engine/src/amp_builder.cpp`, `tests/test_amp_builder.cpp`
- Modify: `engine/CMakeLists.txt`, `tests/CMakeLists.txt`

**Interfaces:**
- Consumes: `BlockCatalogue`, `loadAmpDef(const std::string&, const FileReader&)`.
- Produces:
```cpp
struct BlockInstance { std::string instance, kind, variant; int version = 1; };   // instance: "G1", "G2", "I1", "S1" ... never reused in a recipe
struct AmpRecipe {
    std::string id, name, colour;                        // id: UUID text; colour: "#rrggbb"
    std::vector<BlockInstance> blocks;                   // order = signal order
    std::map<std::string, double> partFactors;           // component edits by prefixed part name
    int nextInstance = 1;                                // counter for new instance ids
};
struct AmpBuildResult {
    bool ok = false; std::string error;
    std::string ampJson;
    std::map<std::string, std::string> files;            // preamp.net, stage2.net ..., poweramp.net
    std::vector<std::string> partNames;                  // every R/C name in the netlists, prefixed
};
AmpBuildResult buildAmp(const AmpRecipe&, const BlockCatalogue&, bool monolithic = false);
AmpDef loadBuiltAmp(const AmpBuildResult&);              // loadAmpDef(result.ampJson, reader over result.files); throws on a failed build
```
- Build rules the code must follow: part and internal node names get `<instance>_` prefix (`$` placeholders in the fragment, nodes in/out/`0`/`x` are not prefixed); block n's `out` is node-joined to block n+1's `in`; a cut (new stage file) after every gain block and before the power block, repeating the next block's `inputLoad` in the upstream stage and adding `S VL<n> <node> 1 0` at the cut with `"links"` in amp.json; each stage's `V VRAIL x <100*Itotal/Istage> 450` with the stage current from `supplyMilliamps`; knobs map `gain` roles to `volume`, `volume2`, `clean_gain` in order (a fourth gain pot is an error), `bass/middle/treble/master/presence` to the slots of the same name; probes `V1..Vn` on each gain block's plate node plus `OUT`; `monolithic=true` writes one netlist with no cuts (reference for tests).

- [ ] **Step 1: Write the failing tests**: `"a recipe builds and loads"` (recipe: input high, gain normal ×2, stack marshall, master, pi longtail, power el34x4 — variants exist after Task 3; for now use stub variants added with `BlockCatalogue::add` in the test) asserts `result.ok`, `loadBuiltAmp(result).preamp.stages.size() == 2`, no duplicate names in `partNames`, every name starts with its block's instance id except the fixed input/supply parts; `"a fourth gain pot is refused"` asserts `ok == false` and `error` mentions "gain"; `"inserting a stage keeps the other names"` builds a recipe, inserts a block before `G2`, and asserts `G2_*` part names are identical before and after.
- [ ] **Step 2: Run to see failure**, then **Step 3: Implement** `buildAmp` and `loadBuiltAmp` in `engine/src/amp_builder.cpp` (text substitution on fragments; keep one function per rule: `prefixFragment`, `joinBlocks`, `groupStages`, `writeSupply`, `writeAmpJson`).
- [ ] **Step 4: Run** `build\tests\sas_tests.exe "a recipe*"` and the other two names — PASS.
- [ ] **Step 5: Commit** `feat: amp recipe and builder core`.

### Task 3: First catalogue (one variant per kind) and the tile tool

**Files:**
- Create: `blocks/input/{high,low}`, `blocks/gain/{cold,normal,hot}`, `blocks/stack/marshall`, `blocks/master/volume`, `blocks/pi/longtail`, `blocks/power/el34x4`, `tools/gen_block_tiles.py`, `tools/amp_build_check.cpp`
- Modify: `tools/CMakeLists.txt` (target `sas_amp_build_check`), `tests/test_amp_builder.cpp`

**Interfaces:**
- Consumes: Task 2 builder. Values start from the JCM800 2203 (`amps/jcm800_2203/preamp.net`, `poweramp.net`): input `1M` + `68k`; gain normal = V1A of the 2203 (100k plate, 2k7 / 0.68u cathode), cold = 1k5 unbypassed cathode, hot = 150k plate and 820 / 22u; stack = the 2203's TMB stack; master = the 2203's volume stage; PI and power from the 2203 power amp (4 EL34, presence, feedback).
- Produces: `tools/gen_block_tiles.py <block folder>` writes `tile.svg` (fixed height 360, own width, wire ends at x=0 and x=width on y=250, ids `wire_$STAGE`, `tube_$KEY-<model>`, `pot_$gain`/`pot_$bass`..., value anchors `val*_*@R:<$name>`); `sas_amp_build_check <recipe.json>` prints build result, validation result and the stage costs.

- [ ] **Step 1: Write the failing test** `"every first-catalogue variant alone converges"`: for each `variants(kind)`, build a minimal recipe around it (defaults for the other kinds), load it, run `Preamp`/`FullAmp` at 48 kHz for 0.5 s with a 0.1 V sine, REQUIRE `newtonFailures() == 0` and a finite, non-zero output.
- [ ] **Step 2: Run to see failure**; **Step 3: Write the fragments** by extracting from the 2203 netlist (keep node names `in`, `out`, `x`, `0`; every part name `$<name>`), the `block.json` files, and run `py tools\gen_block_tiles.py blocks\gain\normal` etc.
- [ ] **Step 4: Run the test** — PASS; also `sas_amp_build_check` on a hand recipe prints sane numbers.
- [ ] **Step 5: Commit** `feat: first block catalogue and tile tool`.

### Task 4: Complete the catalogue and the combination sweep

**Files:**
- Create: `blocks/gain/diodes`, `blocks/follower/cf`, `blocks/stack/{fender,vox,hiwatt,baxandall}`, `blocks/pi/cathodyne`, `blocks/power/{el34x2,6l6gcx2,6l6gcx4,el84x2,el84x4,6v6x2,kt88x2,kt88x4}`, `blocks/master/none`
- Modify: `tests/test_amp_builder.cpp`

**Interfaces:** each variant takes its parts from the factory amp that uses it (Fender stack: `amps/twin_65`; Vox: `amps/ac30_normal`; Hiwatt: `amps/hiwatt_dr103`; Baxandall: `amps/jazz_clean_120`; EL84: AC30; 6V6: tweed; KT88/6550: SVT; cathodyne: Tweed/Bassbreaker). Power variants carry `power.tubes` lists with a `bias_scale` fitted by `sas_bias_cal`.

- [ ] **Step 1: Write the failing test** `"sampled block combinations build and converge or are refused with a reason"`: deterministic seed; 60 recipes across stacks × 1..5 gain stages × power variants; each must either build + converge with `newtonFailures() == 0` at 0.1 V, or `buildAmp().ok == false` with a non-empty `error`.
- [ ] **Step 2: Run to see failure; Step 3: add the variants** (fragments, `block.json`, run `gen_block_tiles.py` on each).
- [ ] **Step 4: Run** `build\tests\sas_tests.exe "sampled block*"` — PASS (tag `[slow]` if it exceeds 60 s).
- [ ] **Step 5: Commit** `feat: full block catalogue and combination sweep`.

### Task 5: Validation and level matching

**Files:**
- Create: `engine/include/sas/amp_validate.h`, `engine/src/amp_validate.cpp`, `tests/test_amp_validate.cpp`
- Modify: `engine/CMakeLists.txt`, `tests/CMakeLists.txt`

**Interfaces:**
- Produces:
```cpp
struct ValidationResult { bool ok = false; std::vector<std::string> reasons; double outputDb = 0; std::vector<double> probeFullScales; };
ValidationResult validateAmp(const AmpDef& def, const std::vector<std::string>& knobGainNames);   // does not modify def
void applyValidation(AmpDef& def, const ValidationResult&);                                       // sets output_db and probe full scales
```
- Checks (spec): DC converges; 2 s of silence stay under the noise floor `kSilenceFloorVolts` (calibrate on the factory amps: the value must pass every one with 6 dB margin); a 0.3 V sine at each grid position (gain pots 0.2/0.5/0.8 each, others default; master 0.5) runs with zero Newton failures; each gain stage's plate stays inside 5..95 % of the rail; level: output at the reference input as in `tests/test_chain.cpp`'s loudness test sets `outputDb` to match the factory reference; probe full scales from a hot run as in the `[.calibrate]` test. Each failure appends a reason in plain English naming the stage ("stage G3 squeals…").

- [ ] **Step 1: Write the failing tests**: `"every factory amp passes validation"` (all `embeddedAmpIds()` with a preamp; skip NAM; this is how the floor is calibrated; tag `[slow]`); `"a stage with no plate load is refused with a reason"` (a recipe whose gain fragment is edited with `partFactors` to 0.1× on the cathode resistor of five stages at grid 0.8 — or a hand-made def — asserts `!ok` and `reasons` non-empty); `"level matching puts a built amp at the reference"` asserts `|outputDb − expected| < 0.5` against the loudness reference.
- [ ] **Step 2: Run to see failure; Step 3: implement** `validateAmp` (reuse `FullAmp`, `Chain`); **Step 4: run** the three — PASS.
- [ ] **Step 5: Commit** `feat: amp validation and level matching`.

### Task 6: Split accuracy of built amps

**Files:**
- Modify: `tests/test_amp_builder.cpp`

**Interfaces:** consumes `buildAmp(..., monolithic)`.

- [ ] **Step 1: Write the test** `"a built amp split in stages matches its one-netlist version"` (`[slow]`): for three recipes (3 stages / 5 stages / 1 stage), run both at 96 kHz on the sine mix used by `split_check.cpp` (0.05, 0.15, 0.3 V), assert level within 0.5 dB and the worst third-octave band within 1 dB.
- [ ] **Step 2: Run** `build\tests\sas_tests.exe "a built amp split*"`; if it fails, **Step 3: fix** the cut input loads in the block `input_load` files (the rule in `docs/PLAN_CPU.md`) until it passes; **Step 4: run again** — PASS.
- [ ] **Step 5: Commit** `test: split accuracy of built amps`.

### Task 7: Recipe JSON and the library

**Files:**
- Create: `engine/include/sas/amp_library.h`, `engine/src/amp_library.cpp`, `tests/test_amp_library.cpp`
- Modify: `engine/CMakeLists.txt`, `tests/CMakeLists.txt`

**Interfaces:**
- Produces:
```cpp
std::string recipeToJson(const AmpRecipe&);                                          // stable key order, pretty-printed
std::optional<AmpRecipe> recipeFromJson(const std::string&, std::string* error);     // nullopt + error on corrupt JSON, missing key, unknown block kind/variant/version
std::string newAmpId();                                                               // UUID v4 text
struct LibraryEntry { std::string id, name; std::filesystem::path path; };
class AmpLibrary {
public:
    explicit AmpLibrary(std::filesystem::path folder);
    std::vector<LibraryEntry> list() const;                                           // skips files that fail to parse
    enum class SaveResult { Saved, NameTaken };
    SaveResult save(const AmpRecipe&, bool replaceSameName);                          // same id → overwrites that file; same name, other id → NameTaken unless replaceSameName
    std::optional<AmpRecipe> load(const std::string& id, std::string* error) const;
    static std::filesystem::path defaultFolder();                                     // Documents/Schematic Amp Sim/Amps
};
```
- [ ] **Step 1: Write failing tests**: `"a recipe survives JSON and rebuilds byte for byte"` (buildAmp twice, through JSON, `files` and `ampJson` equal); `"a corrupt library file is skipped and reported"` (temp folder with garbage, a file naming `gain/ghost`, a version 99: `list()` omits them, `load` returns nullopt with a message naming the block); `"saving a name that exists asks, an id that exists overwrites"`.
- [ ] **Step 2–4: run, implement, run** (`build\tests\sas_tests.exe "a recipe survives*"` etc.).
- [ ] **Step 5: Commit** `feat: recipe JSON and amp library`.

### Task 8: Drawings of a built amp

**Files:**
- Modify: `engine/include/sas/amp_builder.h`, `engine/src/amp_builder.cpp`, `tests/test_amp_builder.cpp`

**Interfaces:**
- Produces: `struct AmpDrawings { std::string preampSvg, powerSvg; };  AmpDrawings buildDrawings(const AmpRecipe&, const BlockCatalogue&);` — each block's tile with `$` replaced by the instance id and `$STAGE` by a stage key (`V<n>` for gain blocks, `TONE`, `MASTER`, `PHASE`), tiles laid out left to right, wrapping at width 1320 with the return wire between rows as the factory chain drawings do, `wire_INPUT` first, `next_power` arrow last; knob ids renamed to the slot params (`pot_volume`, `pot_bass`...).
- [ ] **Step 1: Write the failing test** `"a built amp's drawing has what the Circuit page reads"`: for a 5-block recipe REQUIRE the SVG contains one `pot_<slot>` per knob, a `wire_<key>` per probe label, `tube_` ids, and a value anchor `@R:<part>` / `@C:<part>` for **every** part name in `partNames` (so no part is left out of the drawing); text of an anchor equals the netlist value.
- [ ] **Step 2–4: run, implement `buildDrawings`, run** — PASS; **Step 5: Commit** `feat: drawings of built amps`.

### Task 9: User slots in the processor

**Files:**
- Create: `plugin/UserAmps.h`, `plugin/UserAmps.cpp`
- Modify: `plugin/PluginProcessor.h`, `plugin/PluginProcessor.cpp`, `plugin/ProcessorState.cpp`, `tests/plugin_tests.cpp`, `plugin/CMakeLists.txt`

**Interfaces:**
- Consumes: `AmpRecipe`, `buildAmp`, `loadBuiltAmp`, `validateAmp`, `applyValidation`.
- Produces in `SasProcessor`:
```cpp
static constexpr int kUserSlots = 8;
int userSlotFirst() const;                                      // index of "User amp 1" in amps(); == factory amp count
bool isUserAmp(int amp) const;
void setUserRecipe(int slot, const sas::AmpRecipe& r);          // builds + validates on a background thread; plays the last version that passed
std::optional<sas::AmpRecipe> userRecipe(int slot) const;
struct UserAmpStatus { enum class State { Empty, Building, Ready, Failed } state = State::Empty; std::vector<std::string> reasons; };
UserAmpStatus userAmpStatus(int slot) const;
```
`defs_` is guarded by a lock for the replacement of a slot's `AmpDef` (the chain builder copies the def under it); an empty slot holds a def built from a default one-stage recipe so the choice entry is always playable. The `amp` choice list gets "User amp 1..8" appended in `createParameterLayout` after the factory names; the state tree writes `USERAMPS` (`SLOT n` nodes with `recipe` JSON text) next to `PARTS`; restore rebuilds each slot from its recipe without needing the library.

- [ ] **Step 1: Write the failing tests** (`plugin_tests.cpp`): `"user amp slots sit after the factory amps and leave their indexes alone"` (indexes of `jcm800_2203`, `german_fireball` equal the values in a table captured in the test from the 0.9.0 build; `amps().size() == factory + 8`); `"a recipe in a slot plays and survives the project state"` (set recipe, wait for `Ready` with a timeout of 60 s, select the slot, run audio, REQUIRE non-silent and finite; `getStateInformation` then `setStateInformation` on a fresh processor gives the same recipe and a `Ready` slot with no library); `"an old project (no USERAMPS node) opens with every slot empty"`.
- [ ] **Step 2–4: run to fail, implement, run** — PASS.
- [ ] **Step 5: Commit** `feat: user amp slots`.

### Task 9b: Five gain stages (parameters `gain4`, `gain5`)

**Files:**
- Modify: `plugin/PluginProcessor.h` (`ids::gain4`, `ids::gain5`), `plugin/PluginProcessor.cpp` (two knob parameters appended at the end of the layout, same range/default as `volume2`), wherever the processor maps amp.json `ui` slot names to parameters; `engine/src/amp_builder.cpp` (gain roles 4 and 5 map to `gain4`, `gain5`; a sixth gain pot is the error), `tests/test_amp_builder.cpp`, `tests/test_amp_validate.cpp`, `tests/plugin_tests.cpp`

**Interfaces:**
- The gain-slot order lives in ONE shared helper used by both `writeAmpJson` and `buildDrawings` (closes the Task 8 minor about drift).
- Validation grid: every gain pot (up to five) at 0.2 / 0.5 / 0.8, master and tone at 0.5 (unchanged rule).

- [ ] **Step 1: Write failing tests**: `"five gain stages build, map to gain4 and gain5, and validate or are refused with a reason"` (recipes with 4 and 5 gain blocks across stacks; each passes validation or is refused with a non-empty reason — never a squeal at the output: Review Focus 3); `"a sixth gain pot is refused"`; the sampled sweep covers 1..5 gain stages; plugin: `"gain4 and gain5 exist, sit at the end of the layout and leave older parameters alone"`; a 5-stage user slot plays and its `gain5` knob changes the output.
- [ ] **Step 2–4: run to fail, implement, run** — PASS. Update the spec text (1 to 5 gain stages, `gain4`/`gain5`).
- [ ] **Step 5: Commit** `feat: five gain stages in built amps`.

### Task 10: Revalidation on every edit, edits in the recipe

**Files:**
- Modify: `plugin/UserAmps.cpp`, `plugin/PluginProcessor.cpp`, `plugin/CircuitPage.cpp`, `tests/plugin_tests.cpp`

**Interfaces:**
- Consumes: Task 9. Produces: for a user amp, `setPartFactor` / `clearPartFactors` write to the slot's `AmpRecipe::partFactors` and call `setUserRecipe` (background rebuild + validation, status `Building`); on failure the status is `Failed` with reasons and the slot keeps playing the last passing def; `CircuitPage` shows a part of a user amp in a "pending" tint while `Building` and red with the reason in its tooltip when `Failed`. Removing a block erases `partFactors` whose key starts with that block's `<instance>_`.
- [ ] **Step 1: Write failing tests**: `"an edit that breaks a user amp is refused and the last good version keeps playing"` (edit a gain cathode resistor to 0.1× on five stages at grid 0.8 → `Failed`; audio still non-silent and equal to before); `"undoing the edit validates again and passes"`; `"removing a block drops its edits and keeps the others"` (edits on `G1_R3` and `G2_R3`, remove G1, reload from state: only `G2_R3` survives); `"a project opens without the library file"`.
- [ ] **Step 2–4: run to fail, implement, run** — PASS; **Step 5: Commit** `feat: revalidate user amps on every edit`.

### Task 11: The Builder page

**Files:**
- Create: `plugin/BuilderPage.h`, `plugin/BuilderPage.cpp`
- Modify: `plugin/PluginEditor.cpp` (the tab beside Rack, Tuner, Circuit; show it only when a user slot is selected or on demand), `plugin/I18n.cpp` and the nine `I18n<Lang>.cpp` files, `tests/plugin_tests.cpp`, `plugin/CMakeLists.txt`

**Interfaces:**
- Produces: `class BuilderPage final : public juce::Component { BuilderPage(SasProcessor&, const AmpLookAndFeel&); void setSlot(int slot); void refresh(); }`. Layout as the approved mockup A: a row of block cards (kind, variant label), "+" between gain stages (limited to five gain stages; "+" hidden at five, see Task 9b), a variants panel under the row for the selected card with chips, "Remove stage", name field and colour swatches, status line (`Ready: stable, ~NN % CPU, level matched` / `Building…` / the failure reasons), buttons Test, Save to My amps, Update from library. Every visible string goes through `tr("…")` with an entry in all ten language files (English key first; the other files get their translation).
- [ ] **Step 1: Write failing tests**: `"the Builder page builds a recipe card by card"` (create the page on an editor, call the cards' click paths through public test hooks `BuilderPage::clickCard(int)`, `clickVariant(const juce::String&)`, `clickAdd(int)`, `clickRemove(int)` and assert the slot recipe changes: variant swapped, a gain stage added at the right index, remove drops it); `"every Builder string has a translation in every language"` (iterate a `BuilderPage::strings()` list through `tr` for each language and assert none comes back equal to the English key except proper names).
- [ ] **Step 2–4: run to fail, implement, run**; render once to a PNG with the existing screenshot test hook and look at it.
- [ ] **Step 5: Commit** `feat: Builder page`.

### Task 12: Library in the plugin (My amps, save, update)

**Files:**
- Create: `plugin/UserAmpLibraryUi.cpp` (or inside `UserAmps.cpp`)
- Modify: `plugin/BuilderPage.cpp`, `plugin/PluginEditor.cpp` (amp selector "My amps" section), `tests/plugin_tests.cpp`

**Interfaces:**
- Consumes: `AmpLibrary`. Behaviour (spec): "Save to My amps" → `AmpLibrary::save(recipe, false)`; on `NameTaken` ask Replace / Save as new (new id); "My amps" lists `AmpLibrary::list()` in the amp selector and loads the chosen amp into a free slot (or the current one); "Update from library" loads the same `id`, asks to confirm, replaces the slot's recipe and clears its edits; the library folder comes from `AmpLibrary::defaultFolder()`, overridable by env `SAS_LIBRARY_DIR` for tests.
- [ ] **Step 1: Write failing tests** with `SAS_LIBRARY_DIR` on a temp folder: `"saving a user amp puts it in My amps and loads it into another project"`; `"a library file edited on disk does not change a project until Update from library"`; `"Update from library discards the project's edits"`; `"a corrupt library file shows a message and the plugin keeps running"`.
- [ ] **Step 2–4: run to fail, implement, run**; **Step 5: Commit** `feat: user amp library in the plugin`.

### Task 13: Generic face, quality fallback, notes

**Files:**
- Modify: `plugin/AmpFace.cpp`, `plugin/PluginEditor.cpp`, `plugin/I18n*.cpp`, `tests/plugin_tests.cpp`, `CHANGELOG.md`, `README.md`, `README.es.md`

**Interfaces:** a user amp's `AmpFace` is drawn in code (panel in the recipe's `colour`, the amp name, the knobs the def has, labelled from `ui`); selecting Lite or Eco with a user amp shows a note and the chain runs in Normal (`Quality` order untouched).
- [ ] **Step 1: Write failing tests**: `"the editor builds and renders for a user amp"` (like the existing every-amp editor test); `"Lite and Eco play in Normal for a user amp and say so"`.
- [ ] **Step 2–4: implement, run**; add a CHANGELOG `[Unreleased]` entry (Added: Amp Builder) and README sections (English and Spanish); **Step 5: Commit** `feat: generic face, quality fallback, docs for the amp builder`.

---

## Out of this plan (later)

Open a factory amp in the builder; more than one channel; Lite/Eco for user amps; a drawn faceplate per user amp.

## Self-review

- Spec coverage: blocks/variants (T1,T3,T4), assembly and stage cuts and supply scaling (T2), drawings (T8), validation/level (T5), split accuracy (T6), recipe/library/ids/name clash/update (T7,T12), slots and project copy (T9), revalidation on edits, instance ids, edits dropped with block (T10), Builder page, i18n (T11), generic face, Lite/Eco fallback (T13). The tube rule (fixed by the power block, global `tube` off) is in T4's variants and Global Constraints; the plugin side honouring it is part of T9 (the slot's def has `power.tubes` with one entry, so the global parameter has nothing to swap) — verified by the editor test of T13.
- Names used across tasks: `AmpRecipe`, `BlockInstance`, `AmpBuildResult`, `buildAmp`, `loadBuiltAmp`, `buildDrawings`, `ValidationResult`, `validateAmp`, `applyValidation`, `AmpLibrary`, `recipeToJson`, `recipeFromJson`, `setUserRecipe`, `userRecipe`, `userAmpStatus`, `kUserSlots` are the same in every task that mentions them.
