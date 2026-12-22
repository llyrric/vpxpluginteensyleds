# TeensyFX

A [Visual Pinball X 10.9](https://github.com/vpinball/vpinball) plugin for addressable LED strips and matrices on pinball
cabinets, driven by a Teensy with the DirectOutput
[**TeensyStripController**](https://github.com/DirectOutput/TeensyStripController) firmware (OctoWS2811).

- **Your old DOF effects**, re-implemented and driven at 60 fps.
- **New effects** made for a table: comets, shockwaves, sparkles, lightning, plasma, attract modes. Over 300 table files are in
  [`packs/`](packs) and download by themselves.
- **Generic effects** for tables that have neither.
- Effects light up **where things happen**: a left slingshot on the lower left rail, a top flasher at the top.
- Colors are picked from each table's own backglass and playfield art ([all tables](table-palettes.html)).
- One table file works on any cabinet: it targets zones such as `rails` or `matrix`, not LED numbers.

## Requirements

- Windows 64-bit and Visual Pinball X **10.9** (tested on 10.9.0 Beta, Rev. 7328). There is code for Linux and macOS
  too, but it has never been built or tested there.
- A Teensy running TeensyStripController, with WS2812-type LEDs. If your strips already work with DOF, you have this. Tested with
  firmware 1.2 and 736 LEDs on 3 outputs.
- For the old DOF effects: your config files from the [DOF Config Tool](https://configtool.vpuniverse.com/).

## Install (Windows)

### 1. Download

Get `TeensyFX.zip` from the [latest release](https://github.com/llyrric/vpxpluginteensyleds/releases/latest). Before you extract it, right-click the zip,
choose Properties, tick **Unblock** if it is there, and press OK. (Or [build it yourself](#build-it-yourself).)

### 2. Copy to VPX

Close VPX. Extract the zip and copy the `teensyfx` folder in it to the `plugins` folder of your VPX 10.9 folder (the one with `VPinballX.exe` or `VPinballX_BGFX64.exe`).
You then have, for example, `C:\vPinball\VPX 10.9\plugins\teensyfx\plugin.cfg`.

The next steps use PowerShell. Open it in that folder, with your own path:

```powershell
cd "C:\vPinball\VPX 10.9\plugins\teensyfx"
```

### 3. Describe your LEDs

The plugin needs a `cabinet_layout.json` next to it.

**If your strips work with DOF,** import your cabinet file:

```powershell
.\teensyfx-cli.exe import-dof "C:\DirectOutput\Config\Cabinet.xml" cabinet_layout.json
```

**If not,** write one yourself. This is a 144 LED strip on each side and a 32 x 8 matrix at the back:

```json
{
  "controller": { "type": "teensy", "port": "COM3", "outputs": [256, 144, 144] },
  "zones": [
    { "id": "back", "tags": ["matrix", "backboard", "back"], "type": "matrix", "width": 32, "height": 8,
      "first_led": 1, "arrangement": "BottomUpAlternateRightLeft", "color_order": "GRB", "brightness": 0.1,
      "placement": { "x0": 0, "y0": 1, "x1": 1, "y1": 1 } },
    { "id": "right", "tags": ["strip", "rails", "right_rail", "right"], "type": "strip", "count": 144,
      "first_led": 257, "arrangement": "TopDownLeftRight", "color_order": "GRB", "brightness": 0.1,
      "placement": { "x0": 1, "y0": 1, "x1": 1, "y1": 0 } },
    { "id": "left", "tags": ["strip", "rails", "left_rail", "left"], "type": "strip", "count": 144,
      "first_led": 401, "arrangement": "TopDownLeftRight", "color_order": "GRB", "brightness": 0.1,
      "placement": { "x0": 0, "y0": 1, "x1": 0, "y1": 0 } }
  ]
}
```

- `port`: `.\teensyfx-cli.exe ports` lists them.
- `outputs`: how many LEDs are on each Teensy output, in order.
- `first_led`: counted from 1 across all outputs, so the second output here starts at 257.
- `brightness`: limit for the zone, 0 to 1. **Start low.** At full white, many LEDs can draw more current than your power
  supply can give.
- `placement`: where the zone's corners are. `x` runs from left (0) to right (1), `y` from front (0) to back (1).
- `tags`: use the [standard names](docs/ledfx-format.md#standard-zone-tags), as table files look for them.

Everything else, such as `corrections` for panels that look dimmer, is explained in the
[layout schema](schema/cabinet_layout.schema.json). A real example is
[`layouts/cabinet_layout.llyrric.json`](layouts/cabinet_layout.llyrric.json).

### 4. Test the LEDs

Close VPX and anything else that uses the Teensy: only one program can use it at a time.

```powershell
.\teensyfx-cli.exe layout cabinet_layout.json
.\teensyfx-cli.exe probe cabinet_layout.json
.\teensyfx-cli.exe test cabinet_layout.json zones
.\teensyfx-cli.exe test cabinet_layout.json chase
.\teensyfx-cli.exe test cabinet_layout.json rgb
```

- `zones` gives each zone its own color, to check that each one is in the right place.
- `chase` shows the direction. If a strip or matrix runs the wrong way, change its `arrangement`.
- `rgb` shows red, then green, then blue. If the colors are swapped, change `color_order`.

### 5. Take the Teensy away from DOF

If DOF also drives the Teensy, the two cannot run together. DOF can keep your other devices (LedWiz, KL25Z, PinOne and so on):

1. Make a copy of DOF's `Cabinet.xml` as a backup.
2. In `Cabinet.xml`, remove the Teensy controller and the LED strip toys on it.

[`tools/windows`](tools/windows) has two scripts that switch between DOF and TeensyFX. They swap in a cabinet file without the
Teensy, which you make yourself and call `Cabinet.no-teensy.xml`. Edit the two paths at the top of both scripts first.

### 6. Turn it on

With VPX closed, open `%APPDATA%\VPinballX\10.9\VPinballX.ini` in Notepad and add this at the end (if the section is
already there, only set `Enable`). The scripts of step 5 do this for you.

```ini
[Plugin.TeensyFX]
Enable = 1
```

### 7. Check it

Start VPX and a table. In **F12 > Plugin Settings > TeensyFX**, set "Test pattern" to "Zone colors", then back to "Off". The
community table files download in the background the first time.

## Which effects a table gets

1. Its **TeensyFX file**, if it has one. The first of these that matches is used:
   1. `<table file name>.ledfx.json` next to the `.vpx`
   2. the folder set as `packs_folder` in `cabinet_layout.json`, handy to share between two VPX folders
   3. `packs\` in the plugin folder
   4. the downloaded community files
2. If not, its **old DOF effects**.
3. If it has neither, the **generic effects**.

To prefer DOF, for all tables or just one, change "Effects" or "Effects for this table" in the menu.

The DOF effects come from the folder in the layout's `dof` section, which `import-dof` fills in. If you wrote the layout yourself, add
it: the folder, the number in `directoutputconfig<N>.ini`, and which config column goes to which zone.

```json
"dof": {
  "config_dir": "C:\\DirectOutput\\Config",
  "ledwiz": [ { "number": 30, "outputs": { "1": "back", "4": "right", "7": "left" } } ]
}
```

Check a table with `.\teensyfx-cli.exe dof-check cabinet_layout.json afm`, using its ROM name.

## Settings in the game

**F12 > Plugin Settings > TeensyFX.** Changes show right away, except the COM port.

| Setting | What it does | Default |
|---|---|---|
| Effects | Old DOF effects, or TeensyFX files (DOF when a table has none) | TeensyFX files |
| Effects for this table | Overrides it for the running table | Global setting |
| Brightness | All LEDs, below the limits in your layout | 100 % |
| Gamma | 1 is linear like DOF; higher makes dim colors darker | 1 |
| Legacy DOF effects / Generic effects strength / Pack effects | Strength of each kind | 100 % |
| Generic effects | When they run: never, tables without a pack or DOF effects, tables without a pack, always | Without a pack or DOF effects |
| Colors from the table art | Picks the effect colors from the table's art | On |
| Front end attract mode | Plays the selected table's attract mode in VPX's front end | On |
| Download community packs | Once a day, when VPX starts | On |
| Frame rate | LED updates per second | 60 |
| Test pattern | Hardware test patterns | Off |
| COM port | Overrides the port of the layout | Empty |

## Make your own effects

The format is described in [docs/ledfx-format.md](docs/ledfx-format.md). To start from a table's DOF effects:

```powershell
.\teensyfx-cli.exe convert cabinet_layout.json afm
.\teensyfx-cli.exe validate packs\afm.ledfx.json
.\teensyfx-cli.exe play cabinet_layout.json packs\afm.ledfx.json --events "S1@0.5 S13@2" --seconds 5
```

`convert` writes to `packs_folder` if your layout sets one, else to `packs`. Add `--dry` to `play` to try a file without LEDs.
Run `teensyfx-cli.exe` alone to see all commands, such as `table-map` (where a table's events happen) and `palette` (its colors).

To share a file, see [Community packs](docs/ledfx-format.md#community-packs).

## Troubleshooting

Look for `TeensyFX` in `%APPDATA%\VPinballX\10.9\vpinball.log`.

| Problem | Try |
|---|---|
| `Cannot load the cabinet layout` | Put `cabinet_layout.json` next to the dll, and check it with `teensyfx-cli.exe layout cabinet_layout.json` |
| `no answer from the controller`, or the port cannot be opened | Another program (DOF, VPX, a test tool) has the Teensy, or the port is wrong: see `teensyfx-cli.exe ports` |
| Wrong place, direction or colors | Repeat step 4 |
| Too dim or too bright | "Brightness" in the menu, then `brightness` of each zone in the layout |
| LEDs flicker or turn off on bright effects | The power supply may be overloaded: lower `brightness` in the layout |
| A table has no effects | Check it has a TeensyFX file or a DOF line. "Generic effects" set to "Always" shows that the LEDs work |
| Dark in the front end | Normal for a table without a TeensyFX file, or whose file has no attract mode |

## Build it yourself

You need [Visual Studio 2022](https://visualstudio.microsoft.com/) with "Desktop development with C++",
[CMake](https://cmake.org/) 3.20 or newer, and [Git](https://git-scm.com/).

In PowerShell:

```powershell
git clone https://github.com/llyrric/vpxpluginteensyleds.git
cd vpxpluginteensyleds
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

You get `plugin-teensyfx64.dll` and `teensyfx-cli.exe` in `build\Release`. The VPX plugin headers are included.

Then close VPX and copy the files, in the same PowerShell window. Change the first line to your VPX 10.9 folder:

```powershell
$vpx = "C:\vPinball\VPX 10.9"
$to = "$vpx\plugins\teensyfx"
New-Item -ItemType Directory -Force $to
Copy-Item build\Release\plugin-teensyfx64.dll, build\Release\teensyfx-cli.exe, package\plugin.cfg $to
```

## Update or remove

- **Update:** close VPX, download the latest release (or run `git pull` and build again) and copy the new dll and `teensyfx-cli.exe`. Keep your `cabinet_layout.json` and
  `packs`. Community files update by themselves.
- **Go back to DOF:** restore your `Cabinet.xml` and set `Enable = 0`. **Remove:** also delete the `plugins\teensyfx` folder.

## Status

Working and tested on a real cabinet. The DOF effects were checked against the full public config: 1776 tables, 79,000 effects.
Events get a position on 462 of 465 tables tested. Plans and progress are in [docs/roadmap.md](docs/roadmap.md).

On Linux and macOS, try `cmake -S . -B build -DCMAKE_BUILD_TYPE=Release` and `cmake --build build` (untested).

## License

GPL-3.0-or-later (the plugin links the GPL-3.0-or-later VPX plugin SDK). Third party files keep their
own license headers (`third_party/vpx-plugin-sdk/plugins/pinmame` is BSD-3-Clause).
