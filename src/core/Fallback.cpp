// SPDX-License-Identifier: GPL-3.0-or-later
#include "teensyfx/Fallback.h"
#include "teensyfx/Json.h"
#include "teensyfx/Util.h"

#include <filesystem>

namespace teensyfx {

// Uses events every table sends: PinMAME GI / solenoids / switches, and the DOF calls (E events) of tables
// without a rom, which have no switch events. The spots of "burst" effects come from the event numbers,
// so a given solenoid or switch always lights the same place.
const char* DefaultFallbackJson()
{
   return R"JSON({
  "$schema": "https://raw.githubusercontent.com/llyrric/vpxpluginteensyleds/main/schema/ledfx.schema.json",
  "format": "ledfx",
  "format_version": 1,
  "name": "TeensyFX generic effects",
  "author": "TeensyFX",
  "version": "1.0",
  "description": "Layer 1: effects for any table, driven by GI, solenoids, switches and DOF calls (E events of tables without a rom). Copy to fallback.ledfx.json next to the plugin to change it.",
  "effects": [
    {
      "id": "gi_glow",
      "type": "solid",
      "trigger": { "events": "G*", "mode": "follow" },
      "zones": "all",
      "color": "$palette.highlight",
      "opacity": 0.25,
      "fade_in_ms": 400,
      "fade_out_ms": 600
    },
    {
      "id": "solenoid_burst",
      "type": "burst",
      "trigger": "S*|E*",
      "zones": ["rails"],
      "color": "$palette.primary",
      "color2": "$palette.highlight",
      "duration_ms": 400,
      "fade_out_ms": 350,
      "cooldown_ms": 150,
      "max_instances": 6,
      "params": { "radius": 0.12, "grow": 0.6 }
    },
    {
      "id": "switch_spark",
      "type": "burst",
      "trigger": "W*",
      "zones": ["rails"],
      "color": "$palette.accent",
      "opacity": 0.7,
      "duration_ms": 180,
      "fade_out_ms": 160,
      "cooldown_ms": 100,
      "max_instances": 6,
      "params": { "radius": 0.04, "grow": 0.3 }
    },
    {
      "id": "attract_back",
      "type": "rainbow",
      "trigger": { "mode": "idle", "events": "W*|E*", "after_ms": 20000 },
      "zones": ["backboard", "matrix"],
      "opacity": 0.6,
      "fade_in_ms": 3000,
      "fade_out_ms": 400,
      "params": { "speed_hz": 0.15, "scale": 1 }
    },
    {
      "id": "attract_rails",
      "type": "comet",
      "trigger": { "mode": "idle", "events": "W*|E*", "after_ms": 20000 },
      "zones": ["rails"],
      "color": "$palette.highlight",
      "color2": "$palette.primary",
      "opacity": 0.8,
      "fade_in_ms": 3000,
      "fade_out_ms": 400,
      "params": { "count": 2, "period_ms": 2500, "length": 0.3 }
    }
  ]
}
)JSON";
}

bool LoadFallbackPack(const std::string& path, LedFxPack& out, ParseReport& report)
{
   std::error_code ec;
   if (!path.empty() && std::filesystem::exists(PathFromUtf8(path), ec))
   {
      if (LoadLedFxFile(path, out, report))
      {
         out.sourcePath = path;
         return true;
      }
      report.warnings.push_back(path + " not loaded (" + report.error + "), using the built-in generic effects");
      report.error.clear();
   }
   JsonValue root;
   JsonError jerr;
   if (!ParseJson(DefaultFallbackJson(), root, jerr))
   {
      report.error = "built-in fallback: " + jerr.ToString();
      return false;
   }
   out = LedFxPack();
   return ParseLedFx(root, out, report);
}

} // namespace teensyfx
