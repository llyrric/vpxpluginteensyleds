# TeensyFX

A [Visual Pinball X 10.9](https://github.com/vpinball/vpinball) plugin for better, easier addressable LED
effects on pinball cabinets: LED strips and matrices driven by a Teensy running the DirectOutput
**TeensyStripController** firmware (OctoWS2811).

TeensyFX drives the Teensy directly and paints effects in layers:

| Layer | What | Status |
|---|---|---|
| 0 legacy | The table's existing DOF config effects (`directoutputconfig<N>.ini` + `DirectOutputShapes.xml`), re-implemented | **working** |
| 1 fallback | Generic reactive effects (rail bursts, GI breathing, attract) for tables without a pack | planned |
| 2 effects | Shareable `.ledfx.json` packs: comets, shockwaves, sparkles, plasma, ... | **working** |

Packs are resolution independent: they target logical zones (`rails`, `backboard`, `matrix`...) with
normalized coordinates and `$palette.*` colors, so a pack written on one cabinet works on another.
See [docs/ledfx-format.md](docs/ledfx-format.md).

## Status: milestone 2

Working and tested on real hardware (Teensy, firmware 1.2, 720 LEDs on 3 outputs):

* Teensy driver: handshake, resync, change-only updates, **60 fps** with every LED changing
  (one pixel command per frame spanning all outputs, each command acknowledged before the next).
* Cabinet layout (`cabinet_layout.json`), importable from a DOF `Cabinet.xml`, including serpentine
  matrices, color order and DOF brightness caps (`Linear0To<N>` curves).
* Compositor with blend modes and live layer mixes, 13 effect types, `.ledfx.json` parser and schema.
* VPX plugin: PinMAME / B2S events (solenoids, switches, lamps, GI, B2S data), live settings in the F12
  menu, notifications.
* Layer 0: the DOF table configs re-implemented: colors, shifts (`AD`/`ASD`), flicker (`AFDEN`),
  plasma, shapes and animated shapes, rom bitmaps, blink / nested blink, fades, durations (`M`, `MAX`,
  `E`, `W`), `invert`, `nobool`, conditions, layers and table variables. Rom matching, colors and
  variables follow libdof. Checked against the full public config (1776 tables, 79k effects on the
  test cabinet, every setting DOF accepts is built). The LedWiz outputs of the DOF cabinet become the
  layout's `dof` section; the table is found by rom, or by table name through `tablemappings.xml`.
* `teensyfx-cli`: probe the Teensy, test patterns, import DOF cabinets, validate packs, preview packs with
  simulated events (also without hardware), run a table's DOF effects (`dof`), check DOF configs (`dof-check`).

Planned: layer 1, automatic palettes from colorized DMD frames / backglass art,
DMD mirroring on matrices, audio reactive effects, community pack downloads from this repository's
[`packs/manifest.json`](packs/manifest.json).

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

Settings (live, F12 > Plugin Settings > TeensyFX): brightness, gamma, strength of each layer, frame rate,
test patterns, COM port.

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
