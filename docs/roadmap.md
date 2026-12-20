# TeensyFX plan and status

The full plan for the plugin: the original specification (2026-12-15), the decisions made while
building it, and where each part stands. Updated 2026-12-19, after commit cfbbc35.

## Original specification

Build a cross-platform C++20 VPX 10.9 plugin ("TeensyFX") using the VPX 10.9 Plugin SDK
(MsgPI / VPXPlugin.h / ControllerPlugin.h / ScriptablePlugin.h) and CMake. It gives better and
easier Teensy LED effects for strips and matrices, works with the legacy DOF data and layers on top of it.

1. **VPX 10.9 bus integration**
   - Subscribe to PinMAME and B2S events (solenoids, lamps, GI, switches, B2SSetData).
   - Subscribe to the active DMD / display frames (including Serum / VNI colorized RGB frames) and audio energy.
   - Settings in the F12 live menu (brightness, gamma, legacy mix, auto-download, COM port);
     status toasts with PushNotification().
2. **Teensy output**
   - Talk directly over USB serial with the DirectOutput TeensyStripController / OctoWS2811 protocol
     (`R` receive, `O` output, `C` clear, `V` version, `M` max LEDs) at 60-120 fps on its own render thread.
   - Map the hardware once in `cabinet_layout.json` (rails, backbox matrix, undercab -> Teensy pins,
     LED ranges, serpentine matrices).
3. **Layered compositor**
   - Layer 0 (optional): the table's legacy DOF configs (`directoutputconfig*.ini` + shapes), with
     optional smoothing / decay.
   - Layer 1 (generic fallback): reactive rail bursts, GI breathing, attract and audio modes for tables
     without effects.
   - Layer 2 (custom effects): additive / alpha-blended procedural effects (comets, shockwaves,
     particles, plasma, DMD mirroring).
4. **Automatic colors**
   - Dominant and accent palette from the live Serum / VNI colorized DMD frames.
   - For tables without a color DMD: colors from the `.directb2s` art or the table's media images.
5. **Shareable packs and updates**
   - Resolution-independent `.ledfx.json` format: logical zones, normalized 0-1 coordinates, `$palette.*` colors.
   - On a background thread, check a cached GitHub `manifest.json` by rom / VPS ID and download matching
     community packs without blocking play.

## Decisions

- Layer 0 re-implements the DOF configs inside TeensyFX (not libdof over ArtNet).
- DOF stays the default owner of the Teensy. Switch with `Use TeensyFX for LED strips.cmd` /
  `Use DOF for LED strips.cmd` (they swap the DOF `Cabinet.xml`).
- Firmware 1.2: wait for each command's ack, one `R` command spanning all outputs, so 60 fps is the maximum.
- Keep the DOF brightness cap of the strips (`Linear0To16`, 0.063).
- "Generic effects" is chosen per table in F12 (Always is saved in the table's own .ini). The global
  default stays "tables without a pack or DOF effects".
- Packs live in github.com/llyrric/vpxpluginteensyleds under `packs/` with `packs/manifest.json`.

## Milestones

| # | What | State |
|---|---|---|
| 1 | Teensy driver, cabinet layout (with `import-dof`), compositor, `.ledfx.json` parser and schema, F12 settings, CLI, AFM sample pack | Done, d572aeb |
| 2 | Layer 0: the DOF configs re-implemented (`dof`, `dof-check`) | Done, d8839ac, checked in VPX with AFM |
| 3 | Layer 1 generic effects (built-in pack, `S*` wildcards, `idle`, `cooldown_ms`, `burst`) and event positions from the table file | Done, 680c8dc, checked on Grand Lizard |
| 4a | Automatic colors from the backglass and playfield art, `$event` colors | Done, 7affdbc, checked on Grand Lizard |
| 5 | Community pack downloads (manifest, daily, F12 switch) | Done, cfbbc35, live download tested |

## Still to do

- **Colors from colorized DMD frames** (Serum / VNI): subscribe to the display frames and feed the palette.
- **DMD mirroring** on the back matrix (PF Back, 54x8, output 1). The matrix hardware was fixed by the
  user and works (2026-12-19).
- **Audio-reactive effects**: the engine already polls an audio level (`Engine::SetAudioLevelProvider`),
  but nothing feeds it yet; the plugin needs an audio energy source. Then audio for the Layer 1 attract mode.
- **Layer 0 smoothing / decay**: packs can set `legacy.smoothing_ms`; it is read but not applied yet.
- **Particles** effect for Layer 2 (comets, shockwaves, plasma and the others exist).
- **VPS ID matching**: packs and the manifest accept `vps_ids`, but the plugin does not know the table's VPS ID yet.
- **More packs** in the repository beyond AFM.
- **Cross-platform**: the code has a POSIX serial port, but only the Windows build has been built and tested.
