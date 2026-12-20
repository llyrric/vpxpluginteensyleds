# Attract sequence

The attract mode is a 36-second loop of six scenes. Each scene has a matrix effect (zone `pf_back`) and a rails effect (zone `rails`). The same effects play in the VPX front end while the table is selected: the plugin takes every effect with an `idle` trigger and starts it right away, so a table gets front-end lights just by having an attract sequence.

Every attract effect uses these same settings; only `window_ms` changes from scene to scene:

```json
"trigger": { "mode": "idle", "events": "W*", "after_ms": 20000 },
"fade_in_ms": 2000, "fade_out_ms": 400, "repeat_ms": 36000, "window_ms": [START, END]
```

`window_fade_ms` (default 500) fades each scene in and out at its edges. An effect's time restarts at the start of its window, so scrolling text starts from the right edge each time.

## Pattern (tell the table's story)

| Scene | Length | Matrix | Rails |
|---|---|---|---|
| 1. Setting | ~7-8 s | the world: rain sideways (space), green rain (Martians), fire (hell) | slow rain or slow comets in the theme colors |
| 2. Title | ~6.5 s | `text` with the table's name, `color_loop` through the palette | comets or a sweep |
| 3. Action | ~5.5 s | hyperspace, arcs, plasma | fast rain or sparkle |
| 4. Words | ~7-8 s | the table's slogan or a famous line, in its own color | `scanner` sweep |
| 5. Energy | ~5 s | arc lightning in two colors, shockwaves | sparkle, converge |
| 6. Finale | ~3-6 s | fireworks on everything | fireworks |

Windows used so far:
- **Galaxy Quest:** [0,8000] [8000,14500] [14500,20000] [20000,28000] [28000,33000] [33000,36000]
- **Attack from Mars:** [0,7000] [7000,13500] [13500,19000] [19000,26000] [26000,29500] [29500,36000]

Text scrolls at `speed` ~22 columns per second. Check that the whole text crosses the matrix within its window: about (56 + 6 × letters) / speed seconds.
