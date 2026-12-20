# `.ledfx.json` effect packs

A pack describes LED effects for one table (or a family of roms) without knowing anything about the
cabinet it runs on. Effects target **logical zones** (`rails`, `left_rail`, `backboard`, `matrix`, ...),
positions are **normalized** (0.0 - 1.0) and colors can be **palette tokens** (`$palette.accent`), so
the same pack works on any cabinet whose `cabinet_layout.json` tags its zones.

JSON schema: [`schema/ledfx.schema.json`](../schema/ledfx.schema.json). Comments (`//`, `/* */`) and
trailing commas are accepted. Check a pack with:

```
teensyfx-cli validate my_table.ledfx.json --layout cabinet_layout.json
```

## Where packs are found

1. `<table file name>.ledfx.json` next to the table's `.vpx` (always used for that table)
2. The shared packs folder, `packs_folder` in `cabinet_layout.json` (absolute, or relative to the layout): one
   folder for several VPX installs, matched by `match` (best score wins)
3. `packs/` in the plugin folder, matched the same way
4. `cache/` in the plugin folder: community packs, downloaded from this repository's `packs/` folder (see
   [Community packs](#community-packs)). Your own packs win over them for the same table.

## Old DOF effects or TeensyFX files

Each table runs either its **old DOF effects** (its line in the DOF config tool's `directoutputconfig<N>.ini`)
or its **TeensyFX file** (a pack, found as above). The "Effects" setting (F12 > Plugin Settings > TeensyFX)
chooses for all tables: "Old DOF effects", or "TeensyFX files" (the default), where a table without a file
keeps its DOF effects. "Effects for this table" overrides it for the running table; the choice is saved in
`table-settings.json` next to the plugin (`{ "tables": { "<table file name>": "dof" } }`, or `"teensyfx"`).

Start a table's file from its DOF config:

```
teensyfx-cli convert cabinet_layout.json ft_l5
```

It writes `ft.ledfx.json` into the layout's `packs_folder` (else `packs/` beside the layout), with
one [area effect](#area-effects) per DOF setting, then checks that the file lights the LEDs exactly like the DOF
config: two minutes of random table events, compared frame by frame. Give several roms or table names at once;
`--out DIR` writes elsewhere. An existing file is never replaced unless you add `--force` (your changes would be
lost). Settings DOF skips too (no color, an unknown color, a trigger like `S-2`) are left out and listed.

A file replaces the DOF config line completely (`"legacy": { "enabled": false }`). A pack with
`"legacy": { "enabled": true }` (like the AFM sample) runs its effects over the DOF config line instead.

## Top level

| Key | Description |
|---|---|
| `format` | `"ledfx"` |
| `format_version` | `1` |
| `name`, `author`, `version`, `description` | Free text |
| `match` | `roms` (exact name or prefix: `"afm"` matches `afm_113b`), `tables` (table file names without extension), `vps_ids` (Virtual Pinball Spreadsheet ids) |
| `palette` | Named colors: `"primary": "#20ff40"`. A slot set to `"auto"` takes the color picked from the table art (see [Automatic colors](#automatic-colors)). Standard slots: `primary`, `secondary`, `accent`, `dominant`, `background`, `highlight` |
| `legacy` | Layer 0, the table's DOF config line: `enabled` (default true; files made by `convert` set false), `mix` 0-1 (also scales the area effects), `smoothing_ms` |
| `fallback` | Layer 1, generic effects: `enabled: true` runs them under this pack too (by default they only run for tables without a pack, see the "Generic effects" setting) |
| `effects` | List of effects: [area effects](#area-effects) run in layer 0 (like DOF), the others in layer 2, painted in order |

## Effects

```json
{
  "id": "left_sling",
  "type": "comet",
  "trigger": "S9",
  "zones": ["left_rail"],
  "color": "$palette.primary",
  "color2": "#7a20ff",
  "blend": "add",
  "opacity": 1.0,
  "duration_ms": 450,
  "fade_in_ms": 0,
  "fade_out_ms": 0,
  "speed": 1.0,
  "retrigger": "stack",
  "max_instances": 8,
  "params": { "from": 0, "to": 1, "length": 0.3 }
}
```

| Key | Default | Description |
|---|---|---|
| `type` | required | Effect type, see below |
| `trigger` | required | See triggers |
| `zones` | `"all"` | Zone ids or tags (string or list). Zones the cabinet does not have are skipped |
| `color`, `color2` | white, black | `"#rrggbb"`, `"#rgb"`, `"rgb(r,g,b)"`, a color name (`red`, `orange`, `warm_white`, ...), `"$palette.<slot>"`, or `"$event"`: the color of the light or flasher where the event happened (a red flasher dome gives red), else `$palette.primary` (`"$event.<slot>"` falls back to another slot) |
| `colors`, `colors2` | none | A list of colors to fade through over time instead of a fixed `color` / `color2`, e.g. `["red", "#ffd000", "$palette.accent"]`. Timed effects go through the list once over `duration_ms`; endless ones loop, 1 s per color. `color_ms` (time to fade from one color to the next), `color_hold_ms` (0, time each color holds before fading; set `color_ms` to 0 for hard steps), `color_loop` (true for endless effects: after the last color fade back to the first). `fireworks` gives each rocket the next color of the list |
| `repeat_ms`, `window_ms` | none | Time slots, for sequences of scenes (attract mode): the effect shows only from `window_ms` [start, end] of every `repeat_ms` cycle of its instance, and its time (scrolling text, color lists) restarts at each window. `window_fade_ms` (500) fades it in and out at the window edges. Example: several effects with `"trigger": { "mode": "idle" }`, `"repeat_ms": 36000` and windows `[0, 8000]`, `[8000, 14500]`, ... take turns while nobody plays |
| `blend` | `add` | `add`, `normal` (alpha over), `max`, `multiply`, `screen` |
| `opacity` | 1 | Strength (can exceed 1 with `add`) |
| `duration_ms` | 500, or 0 for `while`/`follow`/`always` | 0 = runs until the trigger releases |
| `fade_in_ms`, `fade_out_ms` | 0 (150 for held triggers) | Envelope |
| `speed` | 1 | Time scale of the animation |
| `retrigger` | `stack` | When triggered while running: `stack` (another instance), `restart`, `ignore` |
| `max_instances` | 8 | Instances of this effect running at once (`stack`) |
| `cooldown_ms` | 0 | After an event starts the effect, the same event can't start it again for this long (spinners, flashers) |

### Triggers

Events use the DOF / B2S names: `S` solenoid, `W` switch, `L` lamp, `G` GI string, `E` B2S
data (`B2SSetData`), `N` mech, `D` display. Several events can be combined with `|`, and a letter with
`*` means any event of that type (`"S*"`: every solenoid). GI strings are levels 0-8 (`follow` scales them).
TeensyFX's own events have names: `dmd_scene` and `dmd_flash` (see [DMD reactions](#dmd-reactions)).

| Trigger | Meaning |
|---|---|
| `"S9"`, `"W43\|W44"` | Start an instance each time one of the events turns on |
| `{ "events": "S9", "mode": "fall" }` | ... each time it turns off |
| `{ "events": "L45", "mode": "while" }` | Active while the event is on, fades out on release |
| `{ "events": "L45", "mode": "follow" }` | Like `while`, intensity follows the value (lamp brightness) |
| `"always"` | Runs for the whole game (ambient) |
| `"game_start"` | Once when the table starts |
| `{ "mode": "idle", "events": "W*", "after_ms": 20000 }` | Active while none of the events changed for `after_ms` (attract mode); `events` defaults to `W*` because lamps and flashers keep blinking in attract mode. `"idle"` alone uses the defaults |

### Coordinates

* **Zone space** (`u`, `v`): 0-1 inside a zone. `u` = left to right, `v` = top to bottom (DOF's
  convention: for playfield strips the top is the back of the cabinet).
* **Cabinet space** (`x`, `y`): 0-1 over the whole cabinet. `x` = left to right, `y` = front (player)
  to back.
* **`axis`** parameter of directional effects: `auto` (default) runs **across a matrix** (left to right)
  and **along a strip from its front end (0) to its back end (1)**. Also `u`, `v`, `x`, `y`.

### Effect types

| Type | Parameters |
|---|---|
| `solid` / `flash` | Constant `color` |
| `pulse` | Smooth bump over `duration_ms` |
| `breathe` | `period_ms` (3000), `min` (0.15) |
| `strobe` | `rate_hz` (10), `duty` (0.5) |
| `gradient` | `color` to `color2` along `axis`; `reverse` |
| `wipe` | Fills `from` (0) to `to` (1) over the duration; `axis`, `softness` (0.05), `period_ms` when endless |
| `comet` / `chase` | Head moving `from` to `to` with a tail tinted by `color2`; `axis`, `length` (0.25), `head` (0.03), `count` (1, heads spread evenly), `period_ms` (1200) when endless |
| `shockwave` | Expanding ring; `space` (`zone` or `cabinet`), `center` ([0.5, 0.5]), `radius` (1), `width` (0.08), `fill` (0, glow inside the ring), `period_ms` when endless |
| `sparkle` | Random twinkles between `color` and `color2`; `density` (0.08), `rate_hz` (6) |
| `plasma` | Animated field between `color` and `color2`; `scale` (2), `space` (`cabinet` or `zone`) |
| `rainbow` | Hue cycle along `axis`; `scale` (1), `speed_hz` (0.3), `saturation` (1) |
| `burst` | Glow around a spot, from `color2` at the edge to `color` at the core; `radius` (0.1), `grow` (0.5, radius growth over the duration), `core` (0.25), `reach` (0.5). The spot is where the event happens on the table when TeensyFX could place it (see [Event positions](#event-positions)): along each LED line at that height or left/right position, full on the line nearest to it and fading out over `reach` on lines farther away. Events it could not place always light the same pixel of the effect (picked from the event number); other triggers a random one |
| `fire` | Flames rising from the bottom of a matrix or the front end of a strip: `color2` (embers, default a darker `color`) to `color` to yellow-white; `height` (0.7 of the zone), `speed` (1.2), `scale` (1, size of the flicker) |
| `meter` | A bar filled along `axis` up to `level`: a number 0-1, `"value"` (default: the trigger's value, for `"mode": "follow"` triggers), or `"count"` (the share of `events`, e.g. `"L41\|L42\|L43"`, that are on: progress lamps); `color` to `color2` along the bar, `fill_ms` (300, fills up when it starts), `track` (0, dim level of the empty part), `softness` (0.02), `tip` (true, bright end at the level), `full_flash` (true, the bar flashes while full) |
| `scanner` | `mode`: `sweep` (back and forth), `converge` (from both ends to the middle), `diverge` (from the middle to the ends), `bounce` (a dropped ball bouncing to rest at the front end / left); `period_ms` (1500, `bounce`: 600 = the first fall), `length` (0.15, tail), `head` (0.02), `elasticity` (0.6, `bounce`); tail tinted by `color2` |
| `lightning` | On a strip: a random stretch of `length` (0.6) flickering, `flash` (0.15, dim flash of the whole strip). On a matrix, `mode` `arc` (default): a jagged bolt shoots across the matrix side to side in `color` with a white core, then crackles: its path jumps to a new shape every `flicker_ms` (50), with forks and flicker. `from` (`left`, `right`, `center`: where it shoots from), `grow_ms` (120, time to cross; 0 = at once), `arcs` (1, bolts at the same time), `amplitude` (0.4 of the height, how far it zigzags up and down), `row` (0-1, height of its middle line, default the middle), `core` (0.5, how white the bolt is), `branches` (2). `mode` `strike`: a leader steps down from the top, then a thick jagged white bolt with `branches` (2) strikes; the sky lights up with each strike (`flash`, 0.45), it goes dark between strikes, and the last one glows out; `bolts` (1, side by side). Both: `strikes` (3), `glow_ms` (250, afterglow) |
| `text` | Matrix only: `text` in a 5x7 font (A-Z, 0-9, `! ? . , : - + ' " / * # % = < > ( ) & $`); `mode` `scroll` (default, right to left; endless instances repeat after `gap` (8) columns) or `center`; `speed` (24 columns/s), `row` (top row, default centered), `spacing` (1), `blink_hz` (0); `color2` shades the letters top to bottom |
| `fireworks` | Rockets rise and burst into sparks. On a matrix: a rocket with a trail, a white flash that lights the sky around it, sparks flying wide that slow down, fall and glitter out; each rocket in its own part of the width. On a strip: up the strip, sparks along it. `rockets` (4), `interval_ms` (400), `sparks` (22), `rise_ms` (450), `burst_ms` (1400), `size` (1), `rocket_colors` (`random`, or `effect`: `color` / `color2`; with `colors` each rocket takes the next color of the list) |
| `rain` | Drops falling down each matrix column and strip; `direction` (`down`, or `up` for rising sparks / bubbles), `density` (1.5 drops per second per column), `speed` (1), `length` (0.3, tail); `color2` tints the tail |

### Area effects

`"type": "area"` is a DOF style effect: what `teensyfx-cli convert` writes, one per DOF setting. It runs with
DOF's own timing rules (the same code as the old DOF effects), on an area of one zone, so a converted file looks
exactly like DOF until you change it. Edit the fields, remove effects, or replace them with the TeensyFX effects
above.

```json
{ "id": "pf_back 3", "type": "area", "trigger": "S15", "zones": "pf_back", "layer": 3, "color": "#ff0000",
  "area": { "left": 65, "top": 0, "width": 10, "height": 80 }, "fill": "flicker",
  "flicker": { "density": 30, "min_ms": 100, "max_ms": 140 }, "duration_ms": 250, "fade_out_ms": 300 }
```

| Key | Description | DOF |
|---|---|---|
| `id` | Zone and DOF setting number, for the log | |
| `trigger` | `"S14\|W45"` (table elements), `"always"`, or `{ "condition": "W13=1 and L41=1" }` | trigger, `ON`, condition |
| `zones` | One zone id | column |
| `layer` | Higher layers are drawn over lower ones | `L` |
| `color`, `color2` | `#rrggbb`, `#rrggbbaa` or a color name; `color2` is the second plasma color | color, `APC` |
| `area` | `left`, `top`, `width`, `height` in percent of the zone (default the whole zone) | `AL` `AT` `AW` `AH` |
| `fill` | `color` (default), `shift` (a moving band: `shift` = `direction` left / right / up / down, `speed`, `acceleration`), `flicker` (`flicker` = `density`, `min_ms`, `max_ms`, `fade_ms`), `plasma` (`plasma` = `speed`, `density`), `shape` (`shape`: a name from `DirectOutputShapes.xml`), `bitmap` (`bitmap` = `file`, `left`, `top`, `width`, `height`, `frame`, and for animations `steps`, `step_size`, `frame_ms`, `direction` frames / right / down, `behaviour` loop / once) | `AD` `AS` `AA`, `AFDEN`..., `APS` `APD`, `SHP`, `ABx` `AAx` |
| `duration_ms` | Stays on this long after the trigger | number |
| `min_duration_ms`, `max_duration_ms` | Shortest / longest time on | `M`, `MAX` |
| `extend_ms` | Stays on this much longer after the trigger turns off | `E` |
| `delay_ms` | Starts this much later | `W` |
| `fade_in_ms`, `fade_out_ms` | Fades | `FU`, `FD` |
| `blink` | `count` (a number, or `"endless"`), `interval_ms`, `pulse_width` (percent on), `low` (0-255 level when off), `nested_interval_ms`, `nested_pulse_width` | `BLINK`, `BPW`, `BL`, `BNP`, `BNPW` |
| `invert` | On while the trigger is off | `INVERT` |
| `analog` | Follows the element's value (0-255) instead of on / off | `NOBOOL` |

Bitmap files are looked up beside the TeensyFX file, then in the DOF config folder; shapes come from the DOF
config folder. The "Legacy DOF effects" strength setting scales area effects too.

## Standard zone tags

Packs should target these tags so they work on any cabinet (the cabinet layout assigns them):

| Tag | Zone |
|---|---|
| `rails`, `left_rail`, `right_rail` | Playfield side strips |
| `backboard`, `back` | Strip or matrix behind the playfield |
| `matrix` | Any 2D matrix |
| `strip` | Any 1D strip |
| `undercab` | Under cabinet lighting |
| `all` | Everything |

## Attract mode in the VPX front end

While the VPX 10.9 front end shows a table, TeensyFX plays the attract mode of that table's file: its effects with an `"idle"` trigger, starting right away instead of after the quiet time. VPX has no plugin event for the front end selection, so TeensyFX reads `[Frontend] LastTable` from VPinballX.ini, which VPX saves a few seconds after you stop on a table. Tables without a file, or whose file has no idle effects, stay dark. F12 "Front end attract mode" turns it on or off, right away (also "TeensyFX front end lights on-off.cmd" with VPX closed).

## Layers

TeensyFX paints three layers, in this order, onto the LEDs:

0. **legacy**: the table's DOF config effects, re-implemented, or the area effects of its TeensyFX file
1. **fallback**: generic effects for any table: solenoid bursts (and DOF calls), switch sparks and an attract
   mode after 20 s without switch activity. Built in; `teensyfx-cli fallback --export fallback.ledfx.json`
   writes them as a pack to customize, used when placed next to the plugin. They run, per the "Generic
   effects" setting, for tables with neither a pack nor DOF effects (default), tables without a pack,
   always, or never; a pack with `"fallback": { "enabled": true }` always gets them
2. **effects**: the pack's effects

Each layer's strength is adjustable live in VPX (F12 > Plugin Settings > TeensyFX).

## Event positions

When a table starts, TeensyFX reads the table file: the position of every element, and the script, to
find which switch, solenoid, lamp and DOF number belongs to which element. It follows the usual
script conventions:

* switches and DOF calls in an element's event handler: `Sub LeftSlingShot_Slingshot : vpmTimer.PulseSw 51 : DOF 103, DOFPulse`
  places W51 and E103 at `LeftSlingShot` (also `Controller.Switch(n)`, `DTHit`, `B2SSetData`)
* ball stacks and drop targets: `bsL.InitSaucer sw36, 36`, `bsTrough.InitSw ...` with `InitKick`,
  `dtL.InitDrop Array(sw1, sw2), Array(1, 2)`
* solenoids: the elements named in a `SolCallback(n)` line or used in its sub (when they are close together)
* lamps: `Set Lights(23) = l23`, `Lights(23) = Array(...)`, the light's timer interval with `vpmMapLights`
* element names: `sw36` / `sw36a` (switch), `l23` (lamp), `f17` / `Flasher17` (flasher solenoid)

`teensyfx-cli table-map <table.vpx>` shows what it found. Event effects (`burst`) then start where
the event happens; the VPX log lists how many events were placed for the table.

## Automatic colors

When a table starts, TeensyFX picks colors from its art: the backglass image of the `.directb2s` next to
the table and the playfield image inside the `.vpx` (png, jpg and, on Windows, webp). Vivid colors count
most, as dark and grey parts of the art look like nothing on LEDs; the colors are set to full brightness.

| Slot | Picked |
|---|---|
| `primary`, `dominant` | the strongest color of the art |
| `secondary` | the next color at least 45° of hue away (a neighbour hue when the art has a single color) |
| `accent` | a third distinct color, else a light version of `secondary` |
| `highlight` | `primary` mixed with white |
| `background` | a dim `primary` |

Layering: default colors < automatic colors < the generic effects pack < the table pack, except the slots
a pack sets to `"auto"`. The "Colors from the table art" setting turns it off. Art with too little color
(black and white, no image) keeps the default colors. `teensyfx-cli palette <tables.vpx...> --html swatches.html`
shows what each table gets.

### Colors from a colorized DMD

While the table runs, TeensyFX also reads the display VPX shows (the PinMAME DMD, or the Serum / VNI
colorized version when there is one; FlexDMD and LCD displays too). When it is in color, its main hue
replaces `accent` (the generic switch sparks use it) and its second hue `highlight` (a neighbouring
hue when the DMD shows one color), fading over about a second when the scene changes; the art keeps
`primary`, `secondary`, `dominant` and `background`. When the display goes monochrome or stops, the art
colors fade back. A pack that sets `accent` or `highlight` itself keeps its color (unless it sets them to
`"auto"`). Monochrome DMDs give no colors (but still give the reactions below). The "Colors from the table
art" setting turns this off too.

## DMD reactions

TeensyFX makes two events from the display, usable as triggers in any pack:

| Event | When | Value |
|---|---|---|
| `dmd_scene` | The picture changes a lot: a cut or a fast fade to another scene (scrolling text and small animations don't count) | strength 1-255 |
| `dmd_flash` | The picture suddenly gets much brighter (a white flash) | strength 1-255 |

Effects they start are as strong as the event (a small scene change gives a dim pulse). The generic effects
do not use them (they light the LEDs only for table events and DOF calls). `teensyfx-cli dmd <pictures...>`
runs the detection on a sequence of pictures.

## Community packs

Once a day, when VPX starts, the plugin reads [`packs/manifest.json`](../packs/manifest.json) of this
repository and keeps `cache/` in the plugin folder in step with it: new packs and new versions are
downloaded, packs no longer listed are removed. A pack is saved only if it is a valid pack. The
"Download community packs" setting turns it off; `teensyfx-cli packs update` checks right away and
`teensyfx-cli packs list` shows what is in the cache.

To share a pack: add the `.ledfx.json` file to `packs/`, add an entry to `manifest.json` and raise its
`version` whenever the pack changes:

```json
{ "id": "afm", "name": "Attack from Mars", "file": "afm.ledfx.json", "version": "0.1", "roms": ["afm"], "tables": ["Attack from Mars"] }
```

`id` is the cache file name (letters, digits, `_`, `-`); `file` is relative to the manifest (or a https
URL). Test a manifest before publishing it with `teensyfx-cli packs update --url path/to/manifest.json --cache test`.
