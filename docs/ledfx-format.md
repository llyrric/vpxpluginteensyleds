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
2. `packs/` in the plugin folder, matched by `match` (best score wins)
3. `cache/` in the plugin folder (downloaded community packs, coming in a later version)

## Top level

| Key | Description |
|---|---|
| `format` | `"ledfx"` |
| `format_version` | `1` |
| `name`, `author`, `version`, `description` | Free text |
| `match` | `roms` (exact name or prefix: `"afm"` matches `afm_113b`), `tables` (table file names without extension), `vps_ids` (Virtual Pinball Spreadsheet ids) |
| `palette` | Named colors: `"primary": "#20ff40"`. A slot set to `"auto"` will be filled by automatic color matching (later version). Standard slots: `primary`, `secondary`, `accent`, `dominant`, `background`, `highlight` |
| `legacy` | Layer 0, the table's DOF config effects: `enabled` (default true), `mix` 0-1, `smoothing_ms` |
| `fallback` | Layer 1, generic effects: `enabled` (default false when a pack is present) |
| `effects` | List of effects (layer 2), painted in order |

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
| `color`, `color2` | white, black | `"#rrggbb"`, `"#rgb"`, `"rgb(r,g,b)"`, a color name (`red`, `orange`, `warm_white`, ...) or `"$palette.<slot>"` |
| `blend` | `add` | `add`, `normal` (alpha over), `max`, `multiply`, `screen` |
| `opacity` | 1 | Strength (can exceed 1 with `add`) |
| `duration_ms` | 500, or 0 for `while`/`follow`/`always` | 0 = runs until the trigger releases |
| `fade_in_ms`, `fade_out_ms` | 0 (150 for held triggers) | Envelope |
| `speed` | 1 | Time scale of the animation |
| `retrigger` | `stack` | When triggered while running: `stack` (another instance), `restart`, `ignore` |
| `max_instances` | 8 | Instances of this effect running at once (`stack`) |

### Triggers

Events use the DOF / B2S names: `S` solenoid, `W` switch, `L` lamp, `G` GI string, `E` B2S
data (`B2SSetData`), `N` mech, `D` display. Several events can be combined with `|`.

| Trigger | Meaning |
|---|---|
| `"S9"`, `"W43\|W44"` | Start an instance each time one of the events turns on |
| `{ "events": "S9", "mode": "fall" }` | ... each time it turns off |
| `{ "events": "L45", "mode": "while" }` | Active while the event is on, fades out on release |
| `{ "events": "L45", "mode": "follow" }` | Like `while`, intensity follows the value (lamp brightness) |
| `"always"` | Runs for the whole game (ambient) |
| `"game_start"` | Once when the table starts |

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

## Layers

TeensyFX paints three layers, in this order, onto the LEDs:

0. **legacy**: the table's DOF config effects, re-implemented (next milestone)
1. **fallback**: generic reactive effects for tables without a pack (later milestone)
2. **effects**: the pack's effects

Each layer's strength is adjustable live in VPX (F12 > Plugin Settings > TeensyFX).
