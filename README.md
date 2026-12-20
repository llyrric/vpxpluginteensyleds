# TeensyFX

A [Visual Pinball X 10.9](https://github.com/vpinball/vpinball) plugin for better, easier addressable LED
effects on pinball cabinets: LED strips and matrices driven by a Teensy running the DirectOutput
**TeensyStripController** firmware (OctoWS2811).

TeensyFX drives the Teensy directly and paints effects in layers:

| Layer | What | Status |
|---|---|---|
| 0 legacy | The table's old DOF config effects (`directoutputconfig<N>.ini` + `DirectOutputShapes.xml`), re-implemented, or the DOF style "area" effects of its TeensyFX file | **working** |
| 1 fallback | Generic effects for any table, only when something happens: solenoid bursts, switch sparks, DOF calls; attract mode | **working** |
| 2 effects | Shareable `.ledfx.json` packs: comets, shockwaves, sparkles, plasma, ... | **working** |

Packs are resolution independent: they target logical zones (`rails`, `backboard`, `matrix`...) with
normalized coordinates and `$palette.*` colors, so a pack written on one cabinet works on another.
See [docs/ledfx-format.md](docs/ledfx-format.md).

Each table runs either its old DOF effects or its TeensyFX file (F12 "Effects", with a per-table override).
`teensyfx-cli convert cabinet_layout.json <rom>` starts a table's file from its DOF config: one editable "area"
effect per DOF setting, checked to light the LEDs exactly like DOF.

## Status: milestone 3

Working and tested on real hardware (Teensy, firmware 1.2, 720 LEDs on 3 outputs):

* Teensy driver: handshake, resync, change-only updates, **60 fps** with every LED changing
  (one pixel command per frame spanning all outputs, each command acknowledged before the next).
* Cabinet layout (`cabinet_layout.json`), importable from a DOF `Cabinet.xml`, including serpentine
  matrices, color order and DOF brightness caps (`Linear0To<N>` curves).
* Compositor with blend modes and live layer mixes, 14 effect types, `.ledfx.json` parser and schema.
* VPX plugin: PinMAME / B2S events (solenoids, switches, lamps, GI, B2S data), live settings in the F12
  menu, notifications.
* Layer 0: the DOF table configs re-implemented: colors, shifts (`AD`/`ASD`), flicker (`AFDEN`),
  plasma, shapes and animated shapes, rom bitmaps, blink / nested blink, fades, durations (`M`, `MAX`,
  `E`, `W`), `invert`, `nobool`, conditions, layers and table variables. Rom matching, colors and
  variables follow libdof. Checked against the full public config (1776 tables, 79k effects on the
  test cabinet, every setting DOF accepts is built). The LedWiz outputs of the DOF cabinet become the
  layout's `dof` section; the table is found by rom, or by table name through `tablemappings.xml`.
* Layer 1: generic effects from the events every PinMAME table sends (GI level, any solenoid, any
  switch, no switch activity = attract mode). A built-in pack, replaceable by `fallback.ledfx.json`.
  New pack features for it, usable in any pack: `S*` style wildcards, the `idle` trigger, `cooldown_ms`
  and the `burst` effect.
* Automatic colors: the palette is picked from the backglass and playfield art when the table starts, and
  `$event` colors an effect with the light or flasher where the event happened (`teensyfx-cli palette`).
* Event positions: the table file is read when the table starts, the script tells which element each
  switch, solenoid, lamp and DOF event belongs to, and event effects light the LEDs nearest to where it
  happened (a left slingshot hit on the lower left rail, a top flasher at the top). `teensyfx-cli table-map`
  shows the result for a table; 462 of 465 tables tested get positions.
* `teensyfx-cli`: probe the Teensy, test patterns, import DOF cabinets, validate packs, preview packs with
  simulated events (also without hardware), run a table's DOF effects (`dof`), check DOF configs (`dof-check`),
  run or export the generic effects (`fallback`), show where a table's events happen (`table-map`) and the
  colors picked from its art (`palette`).

* Community packs: new and updated packs from this repository's [`packs/`](packs) folder are downloaded
  once a day when VPX starts (`teensyfx-cli packs update` / `packs list`).

Planned: colors from colorized DMD frames,
DMD mirroring on matrices, audio reactive effects.

## Install (Windows)

1. Copy `plugin.cfg`, `plugin-teensyfx64.dll` and `teensyfx-cli.exe` to `<VPX>\plugins\teensyfx\`.
2. Make your layout: `teensyfx-cli import-dof <DOF folder>\Cabinet.xml <VPX>\plugins\teensyfx\cabinet_layout.json`,
   then check it with `teensyfx-cli layout cabinet_layout.json` and `teensyfx-cli test cabinet_layout.json chase`.
3. Put packs in `<VPX>\plugins\teensyfx\packs\`, or next to a table as `<table name>.ledfx.json`.
4. Layer 0 reads the DOF config folder named in the layout's `dof` section (`import-dof` fills it from
   `GlobalConfig.xml`'s `IniFilesPath`, or uses the cabinet file's folder). Check a table with
   `teensyfx-cli dof-check cabinet_layout.json <rom>` and preview it with
   `teensyfx-cli dof cabinet_layout.json <rom> --dry --events "W36@0.5"`.
5. Only one program can use the Teensy's serial port. While DOF drives other devices (LedWiz...), remove
   the Teensy from DOF's cabinet file and enable TeensyFX: [tools/windows](tools/windows) has two scripts
   that switch between DOF and TeensyFX (edit the paths at their top).

Settings (live, F12 > Plugin Settings > TeensyFX): brightness, gamma, strength of each layer, when the generic
effects run (tables with neither a pack nor DOF effects by default, tables without a pack, always, never), frame rate,
colors from the table art (on by default), community pack downloads (on by default), test patterns, COM port.

## Build

Requires CMake 3.20+ and a C++20 compiler. The VPX plugin SDK headers are vendored in
`third_party/vpx-plugin-sdk`.

```
cmake -S . -B build
cmake --build build --config Release
```

Windows (Visual Studio 2022): `cmake -S . -B build -G "Visual Studio 17 2022" -A x64`. Linux and macOS
builds use the POSIX serial port backend (not yet tested on real hardware).

## License

GPL-3.0-or-later (the plugin links the GPL-3.0-or-later VPX plugin SDK). Third party files keep their
own license headers (`third_party/vpx-plugin-sdk/plugins/pinmame` is BSD-3-Clause).
