// SPDX-License-Identifier: GPL-3.0-or-later
// Layer 1: the generic effects used for tables without a pack. A built-in pack, replaceable by a
// fallback.ledfx.json file (same format as table packs, "teensyfx-cli fallback --export" writes the default).
#pragma once

#include "teensyfx/LedFx.h"

#include <string>

namespace teensyfx {

// When layer 1 runs (F12 setting): a pack with "fallback": { "enabled": true } always gets it
enum class FallbackMode
{
   Off = 0,
   NoPackNoDof = 1,  // tables with neither a pack nor DOF config effects (default)
   NoPack = 2,       // tables without a pack (on top of the DOF effects)
   Always = 3,
};

const char* DefaultFallbackJson();
// Loads path if it exists, else the built-in pack. report.warnings tells which one was used.
bool LoadFallbackPack(const std::string& path, LedFxPack& out, ParseReport& report);

} // namespace teensyfx
