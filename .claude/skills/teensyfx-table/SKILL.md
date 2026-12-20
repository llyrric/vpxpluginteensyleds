---
name: teensyfx-table
description: Build the complete TeensyFX effects file (.ledfx.json) for one pinball table, covering the back LED matrix, both rails and a 36-second attract sequence that also plays in the VPX front end, learned from the table's own script, the way the Attack from Mars and Galaxy Quest files were made. Use this whenever the user names a table to do next ("lets do Medieval Madness", "next table: Twilight Zone", "make a TeensyFX file for X", "improve the effects for X", "add rails / attract mode to X"), even if they don't say "skill" or "ledfx".
---

# Full TeensyFX effects for a table

A table file replaces the DOF effects for that table completely: the matrix, the rails and the attract mode. It should feel made for that table, because it is built from what the table's script actually does, not from DOF's generic settings.

The two finished examples are the best reference. Read them before you design anything:
- `packs/afm.ledfx.json` (Attack from Mars, matched by rom)
- `packs/galaxyquest.ledfx.json` (Galaxy Quest, matched by table name because it borrows the Space Shuttle rom)

The format is in `docs/ledfx-format.md`. Read its effect types table and its Triggers section each time, because effects and parameters keep being added. The cabinet facts and the user's taste are in `references/cabinet-and-taste.md`; read that file too.

## Workflow

### 1. Find the table and what DOF does now

- The tables are in `E:\pinball files\visual pinball X\Visual Pinball\Tables`. Find the user's .vpx file there, and note its exact file name without `.vpx`: that is the table name to match.
- Find the rom, if any: in the script (`teensyfx-cli table-map "<table.vpx>" --script`), look for `cGameName = "..."`. An original table with no rom uses B2S/DOF `E` events instead of S/W/L. Its file is matched by table name.
- See what DOF does for it: `teensyfx-cli convert layouts/cabinet_layout.llyrric.json <rom or table> --out <scratch> --force`. This writes DOF's effects as "area" effects. They're a list of what DOF reacts to and in which colors, and a starting point to improve, never the result.
- Look for an existing file with the same rom in `packs/` and in `E:\pinball files\TeensyFX packs` before you start, so you don't make a second one.

### 2. Learn the table from its script

Run `teensyfx-cli table-map "<table.vpx>" --script` and read the script. You're looking for the moments a player feels:
- **Solenoids** (`SolCallback(n) = "..."`): the trough and ball release, the autoplunger, kickers and poppers, the knocker, flashers, diverters, motors, toys, and GI relays.
- **Switches** (`Sub swNN_Hit`, `Controller.Switch(NN)`): bumpers, slings, inlanes and outlanes, ramp entries and ramp-made switches, loops, spinners, drop and standup targets, locks, the shooter lane, and the trough.
- **Lamps** only when a lamp means something by itself, such as a mode start lamp or a "shoot again" lamp.
- The table map gives each switch and solenoid a position on the playfield. A placed event can light the matrix or rail beside where it happened (`burst`, `"$event"` colors).

Write yourself a short list: event, what it is, where it is, and how important it is (constant, like bumpers; big, like a jackpot, multiball, a lock or a mode). The big ones get the most spectacular effects. Bumpers and slings get short, quick ones that don't drown everything else.

### 3. Design

Pick 3-4 theme colors from the table's art and story and put them in `palette`. Then design, from top to bottom of the importance list:

- **Matrix (pf_back, 56x8)**: scenes, not shapes. Use text (the table's words: "LOCKED", "JACKPOT", the title), arc lightning, rain sideways for speed and warp, fire, fireworks, round glows (`burst`) placed where the switch is, and shockwaves. A big moment can stack two effects, for example a flash and then text.
- **Rails (pf_left, pf_right)**: motion that follows the ball. Comets go up the rail for launches, slings and inlanes, and down for ramps returning to the flippers. Use the side of the event (a left ramp lights the left rail), lightning for violent moments, rain up or down for big ones, `fire` held in the shooter lane while the ball waits (a `"while"` trigger on the shooter lane switch), and a `burst` glow beside flashers and jets.
- **Attract**: six scenes over 36 seconds that tell the table's story, each one with a matrix effect and a rails effect. See `references/attract.md` for the pattern and exact settings.

Every effect has an `id` that says what it's for, such as `"matrix: left ramp"` or `"rails: jackpot"`, so the user can find it in the log and in the file.

### 4. Write the file

- Start from the top of an existing file: `format`, `format_version`, `name`, `author` "TeensyFX", `version` "1", a `description` that says what the file does, `match`, `palette`, and `"legacy": { "enabled": false }`.
- `match`: use `roms` when the table has its own rom. Use `tables` (all the file names of that table you know of) when the rom is shared with other tables, like Galaxy Quest on the Space Shuttle rom, so the other tables keep their own effects.
- No `"type": "area"` effects. The user wants a table to use either DOF's effects or TeensyFX's, never a mix.
- Work in the session scratchpad, then validate: `teensyfx-cli validate <file> --layout layouts/cabinet_layout.llyrric.json`. Fix every warning: they're usually a parameter in the wrong place or a typo.

### 5. Preview before the user plays it

Run moments of the game through the dry preview and look at the text pictures:

```
teensyfx-cli play layouts/cabinet_layout.llyrric.json <file> --table "<table.vpx>" --dry --events "S1@0.2 W45@1.0" --seconds 3 --every 0.2
```

(`KEY@t` pulses an event for 100 ms; `KEY=v@t` sets a value, for held switches.) Check that:
- the big moments are big,
- the bursts land on the right side,
- text is readable over what's behind it,
- nothing stays lit when the table is quiet,
- the attract scenes change at their times (`W*` idle: run 60 s of no events with `--every 2`).

A light that's too dim or too sparse in the preview will look worse on the cabinet.

### 6. Install, and let the user play it

The paths below are the pincab's. On another PC (no `E:\pinball files\VPX 10.9`), the table and the cabinet can't be reached. Ask for the .vpx file if you don't have it, or write the file from the DOF config and what the user tells you about the table. Then put the finished file in the repo's `packs/` and commit it, and ask the user before pushing it, so the cabinet can get it with a pull. Download the TeensyFX repo (github.com/llyrric/vpxpluginteensyleds) and build `teensyfx-cli` there to validate and preview.

- Copy the file to `E:\pinball files\TeensyFX packs\<id>.ledfx.json`, the packs folder shared by both VPX builds.
- If the plugin code changed, build (`cmake --build build --config Release`) and copy `plugin-teensyfx64.dll` and `teensyfx-cli.exe` into both `E:\pinball files\VPX 10.9\plugins\teensyfx` and `E:\pinball files\VPX 10.9 Legacy\plugins\teensyfx`. VPX must be closed for that, because it locks the DLL.
- Never start VPX yourself. Ask the user to play the table: make sure TeensyFX owns the LEDs ("Use TeensyFX for LED strips.cmd") and, for the attract, wait 20 s without touching anything, or stop on the table in the front end.
- Afterwards, read `C:\Users\pincade\AppData\Roaming\VPinballX\10.9\vpinball.log` from Bash. PowerShell sees a virtualized AppData and won't find it. The log shows:
  - which file was loaded ("Effects: TeensyFX file '...'") and how many effects,
  - any warnings,
  - the front end's choice ("Front end: '...' - attract mode of ...").
- Change what the user didn't like and ask again. Their words about how it looks on the cabinet are the only real test.

### 7. Finish

Once the user is happy with it:
- Put the file in `packs/` in the repo.
- Add its entry to `packs/manifest.json` with `scripts/add-manifest.ps1 -Repo <repo> -Ids <id>,<id>` (it keeps the file's formatting; PowerShell's own JSON writer reformats the whole file). Raise the `version` of the file and of its manifest entry together whenever an existing file changes, so other cabinets download it again.
- Add a line to `docs/roadmap.md`.
- Commit. Ask the user before pushing to GitHub.

## Things learned the hard way

- An unplaced event (often a solenoid) has no position, so a `burst` on the matrix lands at a hash-picked spot. To place a glow beside a jet or a target, trigger it on the switch (for example the jet bumper switches W53-55 on AFM), not the solenoid.
- Text drowns under bright effects in the same moment. Dim what's behind it (`"opacity": 0.35`) and use `"blend": "normal"` on the text.
- Rails need more than you'd think: rain on a rail looked sparse until density 6-8 and speed 6-7.
- Flashing a whole rail for a small event (a red strobe for an outlane) is too heavy. Use a short streak where it happened instead.
- `rain` with `direction` `left` or `right` on the matrix streaks along the rows: warp, hyperspace, speed. On a rail, `left`/`right` mean down/up.
- A table with no rom (an original, or an EM) sends only DOF `E` events. Its attract can't wait on `W*`, or it would start during play. Wait on the events that happen all the time in a game instead (flippers, slings, bumpers, launch), for example `"events": "E101|E102|E103|E104|E105"`.
- A table whose script never starts a controller (no `LoadVPM` / `LoadEM` / `LoadController` call, or `B2SOn` stays false) sends nothing at all. Skip it and tell the user what would fix it.
- A rom match is a prefix that must be followed by `_` or a digit, so `cc` matches `cc_13` but not `ccc`. When a rom is shared with another game (a retheme on an old rom), match by table names only.
- Only write a word like "MULTIBALL" or "JACKPOT" on an event you're sure means that. A solenoid that releases locked balls may also fire in a ball search. When unsure, use a strong effect without the word.
- Look in the Tables folder for other versions of the same table (mods, VPW versions, renamed copies) and put every file name in `match.tables`.
