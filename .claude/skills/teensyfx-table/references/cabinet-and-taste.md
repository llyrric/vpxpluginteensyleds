# The cabinet and the user's taste

## Cabinet

- Back matrix `pf_back`: 56 x 8 LEDs on Teensy output 1 (LEDs 1-448). It shows effects only; the game DMD is a real LCD.
- Rails: `pf_right` LEDs 449-592 and `pf_left` LEDs 593-736. Position 0 is the front (flipper end) and 1 the back. The zone tag `rails` means both.
- Layout file: `layouts/cabinet_layout.llyrric.json` in the repo. The installed copy is `cabinet_layout.json` next to the plugin.
- Shared packs folder: `E:\pinball files\TeensyFX packs`. Both VPX builds search it first.
- DOF owns the Teensy by default. The user switches with "Use TeensyFX for LED strips.cmd" / "Use DOF for LED strips.cmd" in `E:\pinball files\VPX 10.9 settings to install`.
- Claude's writes to %APPDATA% don't reach the user's real files. For anything there, give the user a .cmd in `E:\pinball files\VPX 10.9 settings to install`.

## Taste

- No simple shapes on the matrix ("copy and improve. we dont want simple shapes on the matrix anymore"): no plain bars, blocks or solid fills where DOF had them. Every matrix moment should be a little scene.
- LEDs light only when something happens. No steady glow during play. The attract runs only after the table has been quiet for 20 s.
- No generic PUP effects. One table uses either DOF's effects or a TeensyFX file, never both.
- Lightning on the matrix is a jagged bolt arcing side to side in the table's colors (mode `arc`, the default).
- Keep the plugin's "Generic effects" default as it is. Don't change settings to make a table look right.
- The user rates each table on the cabinet. "Looks great, keep it" or "looks good" means done. Anything else is a list of changes.
