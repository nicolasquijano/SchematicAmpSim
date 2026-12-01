# Amp builder: the user designs an amp from parts (design)

Date: 2026-11-30. Status: draft for approval (questions of the builder check answered).

## Intent

Players want to design **their ideal amp and play it**, inside the plugin. They pick the parts of the circuit block by block (input, gain
stages, coupling, tone stack, master, phase inverter, power section), fine-tune the values of any part on the Circuit page, save the result
to a personal library and use it in any project, like a factory amp. It is an instrument, not a teaching toy: every amp a user can build must
converge, stay stable and sit at the same loudness as the factory amps.

## Goals

- A new **Builder** page (a tab beside Rack, Tuner and Circuit): the amp as a row of block cards, one variant per card, "+" between gain
  stages to add one, a card's variants shown under the row when it is clicked (see the mockup `builder-layout.html`, option A).
- **Blocks with variants** from a fixed, tested catalogue. First catalogue (subject to tuning while building it):
  - Input: high jack / low jack (the JCM800 pair: 1M + 68k, or the divider).
  - Gain stage (1 to 5 of them): cold (large cathode resistor, unbypassed), normal (bypassed), hot (bypassed, larger plate load), with clipping
    diodes at the grid, each optionally with a GAIN pot in front of it.
  - Cathode follower (0 or 1, before the stack).
  - Tone stack: Marshall, Fender (blackface), Vox Top Boost, Hiwatt, Baxandall.
  - Master: none / master volume.
  - Phase inverter: long-tailed pair / cathodyne.
  - Power: 2 or 4 output tubes of EL34, 6L6GC, EL84, 6V6GT, KT88 / 6550; with or without negative feedback; presence (with feedback only).
- **Fine tuning**: the Circuit page of a user amp works as for factory amps: every part has its name and value and can be edited
  (component edits, already there); the edits belong to the user amp and are saved with it. **Every edit is validated again** (decided by the
  user): an edit starts the background validation and level match (a few seconds); while it runs the part shows as pending; if it fails, the
  part is marked red with the reason and the amp cannot be saved to the library until it is fixed or undone. The amp keeps playing the last
  version that passed.
- **Library**: each user amp is a file in a user folder (Windows: `Documents\Schematic Amp Sim\Amps\<name>.sasamp`), usable in any project and
  shareable by copying the file. "My amps" is a section of the amp selector.
- **Projects** carry a copy of the user amp they use, so a project opens the same on another machine or after the library file was changed or
  deleted. Decided by the user:
  - every user amp has a **stable id** (a UUID made when it is first created), kept through renames and when the file is shared; the project
    copy and the library file are linked by that id, not by file or amp name;
  - edits (blocks and part values) go **only to the project's copy** until the user presses "Save to My amps";
  - saving under a name that already exists in the library asks: replace it, or save a new amp (a new id);
  - "Update from library" brings the library's version of that id and discards the project's changes (after a confirmation).
- **Automatic set-up when an amp is saved**: validation (DC operating point converges, no self-oscillation with no input, no failures at a hot
  input), level matching to the factory amps' reference, the preamp split into stages at block boundaries.
- **Open a factory amp in the builder** (later in v1 if time allows): the closest block version as a starting point.

## Non-goals (v1)

- More than one channel. The data model leaves room for channels (a list of chains plus a channel selector), but v1 builds one chain.
- Free schematic editing (placing tubes, resistors and wires by hand). Topology comes only from blocks; values come from fine tuning.
- Lite and Eco for user amps. They need a fitted model per amp (`sas_fit_lite`); v1 runs user amps in Normal, High and Efficient and shows a
  note when Lite or Eco is selected (the amp then plays in Normal). A later step can port the fit to run at save time.
- A drawn faceplate per user amp. User amps get a generic face (the knobs the blocks need, the amp's name, a colour chosen by the user).
- Effects loops, reverb, tremolo, graphic EQ, channel switching inside the amp.

## Anti-goals (a failure even if it technically works)

- A combination that can be built but squeals, motorboats, does not converge or blows the level up. If a block combination is risky, the
  builder must refuse it or fix it, never let it reach the player.
- A user amp that silently changes sound when the plugin is updated (block templates are versioned; a saved amp keeps playing as it was).
- Breaking saved projects: no parameter is renamed, removed or reused; choice lists only grow at the end (docs/RELEASING.md).
- A builder so CPU-hungry that a five-stage amp is unplayable (the split per block keeps each solver small).

## Constraints from the existing code

- `sas::loadAmpDef(jsonText, FileReader)` builds an amp from amp.json text and netlists provided by a callback: a user amp can be generated as
  text and loaded through the same path as the factory amps (no engine fork).
- Preamps already run as stages joined by link sources (`"stages"`, `"links"`, a 1 ohm source at the cut node, the next stage's linear load
  repeated in the previous one; docs/PLAN_CPU.md, the German Fireball split). Block boundaries are natural cuts.
- The plugin's `amp` parameter is a choice list built at start-up from the embedded amps (`PluginProcessor.cpp`), and the chain key packs the
  amp index in 7 bits (`kMaxAmps` = 128). User amps cannot be appended to that list at run time. v1 appends a fixed number of **user slots**
  ("User amp 1" .. "User amp 8") at the end of the list once; which library amp a slot holds is project state, not a parameter. Automation of
  "amp" keeps working.
- The knob parameters are fixed slots (`volume`, `volume2`, `clean_gain`, `bass`, `middle`, `treble`, `presence`, `master`, ...). A user amp maps
  its knobs to slots: 1 to 5 gain stages, each with its GAIN pot, the pots in signal order on `volume`, `volume2`, `clean_gain` and two
  parameters added for this at the end of the layout, `gain4` and `gain5` (user decision 2026-12-01; they were three before); the stack's
  own knobs, `master`, `presence`. The builder enforces "at most five GAIN pots" (a sixth is refused with a reason).
- Circuit drawings are SVGs with named ids the Circuit page reads (`wire_<STAGE>`, `pot_<param>`, `tube_<key>-<label>`, `val..._@R:NAME`, ...).
  They are made offline by Python tools; the plugin has no drawing generator.
- Meters (probes) are per node label; a probe now reads the node of whichever stage is active (commit 0c53796).
- Netlist element names must be unique across the stages of an amp (component edits address parts by name).

## Approaches considered

1. **Block library with pre-drawn tiles (chosen).** Each block variant is a netlist fragment with named in / out nodes and a small SVG tile made
   offline by the existing Python tools. At run time the builder renames the fragment's parts and nodes per position, concatenates the
   fragments into stage netlists (one stage per block or group of blocks), writes the amp.json text and loads it with `loadAmpDef`; the
   drawing is the tiles laid out in a row and joined by wires. Reuses the engine and the drawing conventions; each block is tested once. The
   drawing is a row of tiles, not a schematic laid out for each amp.
2. **Generated netlist, drawing computed in the plugin.** Same circuit generation, but a C++ port of `gen_chain.py` draws any combination.
   Adapts to everything; a big port, and the generic chain drawer is what produced the crossings and gaps fixed in late November.
3. **Builder outside the plugin.** A separate tool writes an amp folder and the plugin only loads it. Cheapest, but the player cannot build
   while playing, which is the point. Rejected.

The user picked approach 1.

## Design (approach 1)

### Block templates (data, embedded in the plugin)

`amps/_blocks/<block>/<variant>/` with:
- `block.json`: id, label (translated through the plugin's i18n), kind (`input`, `gain`, `follower`, `stack`, `master`, `pi`, `power`), the
  in / out node names, the knobs it owns (`param` slot role: `gain`, `bass`, `middle`, `treble`, `master`, `presence`), the parts a variant
  differs in, the supply current it draws (for the supply scaling of a split), a template version number;
- `fragment.net`: the netlist fragment (tubes, R, C, pots) between its in and out nodes, with `$` placeholders for names that get a position
  prefix (`R$3` becomes `G2_R3` for the second gain stage);
- `tile.svg`: the drawing of the block, a fixed height and its own width, wire ends at the in / out anchors, every part with its value anchor
  (`val..._@R:R$3`), pots as `pot_$gain` (renamed to the slot at build time), the tube as `tube_$KEY-<model>`, wires as `wire_$STAGE`.
Power blocks also carry a `poweramp.net` template and the power tile (`circuit_power.svg` style).

### Assembly (engine side, `sas/amp_builder.h`)

`AmpRecipe` (what is saved): name, colour, template versions, the ordered block list (kind, variant), component edits, knob defaults.
`buildAmp(recipe, templates) -> AmpBuildResult { std::string ampJson; std::map<std::string,std::string> files; std::string svgPre, svgPower; }`:
- renames each fragment's parts and internal nodes with its position prefix, joins out-node of block n to in-node of block n+1;
- groups blocks into stages: a cut after each gain stage and before the power section, the next block's linear input load repeated upstream
  (the rule already used by hand in the split amps, encoded per block kind: each block declares its input load as a small fragment);
- writes the supply per stage scaled by the stage's current (docs/PLAN_CPU.md);
- writes amp.json: knobs mapped to slots, probes (one per gain stage, label `V<n>`, on the plate; `OUT` at the output), presets
  ("Default" only), output level, no `lite` block;
- lays out the tiles in rows (wrapping at a fixed width), with the return wire between rows as the factory drawings do.
The result is loaded with `loadAmpDef` like any amp.

### Validation and level (on a background thread: after every change in the Builder and every component edit, and before saving)

The knob positions it must hold at are the **normal ones** (decided by the user), not every knob at maximum: the knob defaults, and a small
grid of every gain pot at 0.2, 0.5 and 0.8 with master at 0.5 and the tone knobs at 0.5 (the builder of this feature may refine the grid; every
factory amp must pass the same check). Checks: DC operating point converges; 2 s of silence give no output above a noise floor (self-oscillation / motorboating
check); a hot input (0.3 V) runs with zero Newton failures; each gain stage's plate stays inside the tube's range. A failure shows on the
Builder page in words ("stage 3 squeals: try a cold stage or fewer stages") and the amp cannot be saved. Level: the output at the reference
input (as the loudness test does) sets `output_db` so the amp matches the factory amps; probes' `full_scale` from a hot-signal run (as
`[.calibrate]` does).

### Plugin side

- **Builder page** (`plugin/BuilderPage.*`): the card row, the variant chips of the selected card, "+" / remove, name and colour, buttons
  Test (builds the amp into the current user slot and plays it), Save to library, and the validation status line (stable, CPU estimate,
  level matched). Built on the existing look-and-feel and widgets.
- **User slots**: 8 entries appended once to the `amp` choice list. A slot holds a recipe (project state). Choosing a user amp from "My amps"
  loads its recipe into a free slot (or the current one) and selects it.
- **Library**: `UserAmpLibrary` reads and writes `.sasamp` files (the recipe as JSON, not the generated netlists: the amp is rebuilt from the
  recipe with the template versions it names).
- **Project state**: the recipes of the slots in use, written in the plugin state next to the component edits.
- **Circuit page** of a user amp: uses the generated SVGs; component edits work as for factory amps.
- **Quality**: Lite and Eco fall back to Normal for user amps, with a note on the page.
- **Face**: a generic faceplate drawn in code: the amp's name, its colour, the knobs it has.

### Block instances (builder's call, recorded here)

Each block in a recipe has an **instance id** given when it is added (`G1`, `G2`, ... never reused in that amp). Part and node names use the
instance id as prefix (`G2_R3`), not the position, so inserting or removing a stage leaves the other blocks' names, and the component edits
on them, as they were. Removing a block drops its edits. Probe labels and drawing keys use the instance id as well, so a meter keeps its stage.

### Power tubes (builder's call, recorded here)

The output tube is part of the power block the user picks (EL34, 6L6GC, EL84, 6V6GT, KT88 / 6550); each power variant is built and
validated with its own tube and bias. The plugin's global `tube` parameter (Stock / EL34 / 6L6GC / 6550) does not apply to user amps (it
stays at Stock and the selector shows the block's tube); `wear` and `unit` apply as for the factory amps.

### Template versions

A block variant whose fragment changes gets a new version; old versions stay in the template set, so a saved amp rebuilds identically. The
recipe stores the version of each block.

## Tests

- Every block variant alone (in a minimal amp around it) converges and passes validation.
- A sweep over block combinations (all stacks x 1..5 gain stages x power sections, sampled) builds, converges and passes validation, or is
  rejected by the builder with a reason.
- The split of a built amp matches the same amp as one netlist within 0.5 dB (as `sas_split_check` does for the factory splits).
- A recipe saved and loaded rebuilds the same netlist (byte for byte) and the same sound.
- A project with a user amp round-trips through the plugin state; a project whose library file is missing still opens and plays.
- The amp parameter keeps its factory entries in order; the user slots are at the end.

## Left to the builder of this feature

- The exact values of each variant (start from the factory amps the variants imitate: JCM800 / Plexi stages, Fender blackface, AC30 Top
  Boost, Hiwatt, the Fireball's stages) and the final catalogue size.
- The tile drawing style details, within the conventions of the existing generated drawings.
- Whether the "open a factory amp in the builder" step makes v1 or waits.
- The noise floor and the thresholds of the validation (calibrate on the factory amps: every factory amp must pass it).
