# TeensyFX plan and status

The full plan for the plugin: the original specification (2026-12-15), the decisions made while
building it, and where each part stands. Updated 2026-12-19, with the DMD colors and hardware tests.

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
- "Generic effects": the default stays "tables without a pack or DOF effects". F12 saves plugin settings
  globally in VPinballX.ini, not per table (checked 2026-12-19).
- Each table runs either its old DOF effects or its TeensyFX file, no mixing (2026-12-19). F12 "Effects"
  chooses for all tables (default "TeensyFX files", which keeps DOF for tables without a file); "Effects for
  this table" overrides it, saved in `table-settings.json` next to the plugin. Files start from the DOF config
  with `teensyfx-cli convert` (CLI only, one table at a time), as DOF style "area" effects to improve on.
- Packs live in github.com/llyrric/vpxpluginteensyleds under `packs/` with `packs/manifest.json`.
- No generic PUP effects (2026-12-19): PUP-driven lighting goes in each table's TeensyFX file. PUP fires on
  the same controller events TeensyFX already gets (S, W, L, G, and E for DOF calls).
- No DMD mirroring: the back matrix (PF Back) is only for effects (2026-12-19). The DMD gives colors, and
  `dmd_scene` / `dmd_flash` triggers for packs.
- The generic effects light the LEDs only when something happens (solenoids, switches, DOF calls); no steady
  GI glow and no DMD pulses (2026-12-19). The colorized DMD colors the switch sparks (`accent`) and burst edges
  (`highlight`); the table art keeps the other slots.
- The 8x8 panels of the back matrix are dimmer than the 32x8: the layout boosts them with `corrections`
  (gain 4.5 on output 1, LEDs 1-128 and 385-432), above the 0.063 cap for those LEDs only.

## Milestones

| # | What | State |
|---|---|---|
| 1 | Teensy driver, cabinet layout (with `import-dof`), compositor, `.ledfx.json` parser and schema, F12 settings, CLI, AFM sample pack | Done, d572aeb |
| 2 | Layer 0: the DOF configs re-implemented (`dof`, `dof-check`) | Done, d8839ac, checked in VPX with AFM |
| 3 | Layer 1 generic effects (built-in pack, `S*` wildcards, `idle`, `cooldown_ms`, `burst`) and event positions from the table file | Done, 680c8dc, checked on Grand Lizard |
| 4a | Automatic colors from the backglass and playfield art, `$event` colors | Done, 7affdbc, checked on Grand Lizard |
| 4b | Live colors from colorized DMD frames (Serum / VNI / any color display), `dmd_scene` / `dmd_flash` triggers, `teensyfx-cli dmd`; backglass found in folder-per-table layouts | Done, checked on Fish Tales (VNI) |
| 5 | Community pack downloads (manifest, daily, F12 switch) | Done, cfbbc35, live download tested |
| 6 | Hardware: test patterns (outputs with pins, blocks of 64 LEDs, one zone at a time), layout `corrections`, `test --sweep`, recovery of a Teensy stuck in a frame, no resend of unchanged frames (stopped the matrix flicker) | Done, checked on the cabinet |
| 7 | Old DOF effects or TeensyFX files: F12 "Effects" + per-table choice, `teensyfx-cli convert` (area effects, frame-by-frame check against DOF: all 1375 convertible tables of the config identical), area effects in the format and schema | Done, checked on the cabinet with Fish Tales |
| 8 | Back matrix 56 wide (all 448 LEDs), shared `packs_folder` for both VPX installs, new effects: fire, meter, scanner, lightning, text (5x7 font), fireworks, rain; `effects-demo` pack | Done, checked on the cabinet |
| 9 | `colors` lists (fade through several colors) for every effect; matrix fireworks and lightning reworked; meter tip and full flash; `play --every` | Done, checked on the cabinet |
| 10 | Lightning `arc` mode: a jagged bolt crackling side to side across the matrix (default on a matrix; the top-down bolt is `mode: strike`) | Done, checked on the cabinet |
| 11 | First table file: Attack from Mars (DOF rail effects + 24 back-matrix effects from the table script); placed bursts are round glows on a matrix (column from left/right, row from how far back) | Done, played on the cabinet |
| 12 | Galaxy Quest file (all TeensyFX: 20 rail + 24 matrix effects, matched by table name); attract sequences for AFM and Galaxy Quest; effect time slots (`repeat_ms` / `window_ms`); sideways rain; front end attract mode (watches [Frontend] LastTable, plays the selected table's attract effects; F12 "Front end attract mode") | Done, checked on the cabinet |
| 13 | Table files for every table in both table folders (the Tables folder and VPX 10.9 Tables), built with the teensyfx-table skill: 336 files in packs/ and the manifest, covering every table that sends events. Checked on the cabinet: Attack from Mars, Galaxy Quest, Avengers Pro, Battlestar Galactica, Black Hole, Black Rose, Blade Runner 2049, Champion Pub, Cirqus Voltaire; the rest are being checked. No file, because the table sends no events: Alice Cooper, Batman 1966 real, Kratos God of War, Legends of Valhalla, Three Angels, Monkey Island, Fireworks Mania, Godzilla LE (PAD), Symphony IX. Avengers now matches every avs rom; the JP's LE tables have their own file (avengers-le: Loki release S12, Hulk arms S56) | Done, cabinet checks in progress |

## Still to do

- **Audio-reactive effects**: the engine already polls an audio level (`Engine::SetAudioLevelProvider`),
  but nothing feeds it yet. Decided (2026-12-19): game sound only (PinMAME / AltSound streams on the VPX
  audio bus), a visualizer in attract mode and a soft glow under the events during play (to re-check now that
  the generic effects have no steady light).
- **Layer 0 smoothing / decay**: packs can set `legacy.smoothing_ms`; it is read but not applied yet.
- **VPS ID matching**: packs and the manifest accept `vps_ids`, but the plugin does not know the table's VPS ID yet.
- **Cabinet checks** of the table files (row 13). Open questions: whether the switches of SPIKE 2 tables (PAD, 1000+) reach TeensyFX (deadpool, foofighters and the Metallica PAD table use them; rush and bond60 use only DOF E events); whether tables that start their own B2S.Server (Star Wars Bounty Hunter, Dark Princess) send events.
- **Cross-platform**: the code has a POSIX serial port, but only the Windows build has been built and tested.
