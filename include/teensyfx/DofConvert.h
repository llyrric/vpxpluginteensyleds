// SPDX-License-Identifier: GPL-3.0-or-later
// TeensyFX - "area" effects: DOF style effects written in a TeensyFX file (.ledfx.json).
//
// teensyfx-cli convert turns a table's DOF config line into a TeensyFX file with one "area" effect per DOF
// setting. Each one keeps DOF's behaviour exactly (the same effect chain runs it: blink, fade, delay, extend,
// shift, flicker, plasma, shapes, bitmaps), but in readable fields that can be edited, removed or replaced by
// TeensyFX effects:
//
//   { "id": "pf_back 3", "type": "area", "trigger": "S14", "zones": "pf_back", "layer": 3, "color": "#ff0000",
//     "area": { "left": 0, "top": 0, "width": 100, "height": 45 }, "fill": "shift",
//     "shift": { "direction": "right", "speed": 300 }, "duration_ms": 500 }
#pragma once
#include "teensyfx/DofConfig.h"
#include "teensyfx/Json.h"

#include <string>
#include <vector>

namespace teensyfx::dof {

struct AreaEffect
{
   std::string id;
   std::string zone;
   int layer = 1;
   Setting setting;            // colors as #RRGGBB / #RRGGBBAA or color names
   std::string bitmapFile;     // fill "bitmap": the picture, relative to the file's folder or the DOF config folder
};

// Reads an "area" effect of a pack. Returns false with an error when it can't be used.
bool AreaEffectFromJson(const JsonValue& v, AreaEffect& out, std::string& error);
// Writes an "area" effect (one line in the file)
JsonValue AreaEffectToJson(const AreaEffect& e);
// The valid elements of a DOF trigger list ("S14|W45|$name"); the others go to dropped
std::string CleanTriggerList(const std::string& text, std::vector<std::string>& dropped);
// True when a pack effect is an "area" effect
bool IsAreaEffect(const JsonValue& v);

} // namespace teensyfx::dof
