// SPDX-License-Identifier: GPL-3.0-or-later
// TeensyFX - .ledfx.json effect packs: resolution independent, shareable effect definitions.
// See docs/ledfx-format.md and schema/ledfx.schema.json for the format.
#pragma once

#include "teensyfx/Color.h"
#include "teensyfx/Events.h"
#include "teensyfx/Json.h"
#include "teensyfx/Palette.h"

#include <memory>
#include <string>
#include <vector>

namespace teensyfx {

struct TriggerSpec
{
   enum class Mode
   {
      Rise,    // start an instance each time one of the events turns on (default)
      Fall,    // start an instance each time one of the events turns off
      While,   // active while any of the events is on (fades out on release)
      Follow,  // active while on, intensity follows the event value (lamp brightness)
      Always,  // always running (ambient)
      GameStart, // once when the table starts
      Idle,    // active while none of the events changed for idleMs (attract mode)
   };
   Mode mode = Mode::Rise;
   std::vector<EventKey> events;  // any of these (DOF style "W43|W44")
   std::vector<char> anyOfType;    // wildcards: "S*" = any solenoid
   int idleMs = 20000;             // Idle mode: quiet time before it starts
   [[nodiscard]] bool Matches(EventKey key) const;
   [[nodiscard]] bool HasEvents() const { return !events.empty() || !anyOfType.empty(); }
};

enum class Retrigger
{
   Stack,    // a new instance starts on top of running ones (default)
   Restart,  // running instances of this effect are restarted
   Ignore,   // ignored while an instance is running
};

struct EffectSpec
{
   std::string id;                 // optional, for logs
   std::string type;               // effect type, see Effects.h (flash, pulse, comet, shockwave, ...)
   TriggerSpec trigger;
   std::vector<std::string> zones; // zone ids / tags, default "all"
   ColorRef color;
   ColorRef color2;                // secondary color (gradients, plasma), default black
   ColorSequence colors;           // "colors": fade through these instead of the fixed color (empty = color)
   ColorSequence colors2;          // "colors2": the same for color2
   BlendMode blend = BlendMode::Add;
   float opacity = 1.f;
   int durationMs = 500;           // 0 = until released (While/Follow/Always)
   int fadeInMs = 0;
   int fadeOutMs = 0;
   float speed = 1.f;              // generic time scale
   int maxInstances = 8;
   int cooldownMs = 0;             // per event: ignore new triggers of the same event for this long
   Retrigger retrigger = Retrigger::Stack;
   int repeatMs = 0;               // "repeat_ms" + "window_ms": shown only from windowStartMs to windowEndMs of every
   int windowStartMs = 0;          // repeatMs of the instance (sequences: attract mode scenes), its time restarting
   int windowEndMs = 0;            // at each window
   int windowFadeMs = 500;         // "window_fade_ms": fade in / out at the window edges
   JsonValue params;               // effect specific parameters
};

struct LegacyOptions
{
   bool enabled = true;            // Layer 0: DOF config effects
   float mix = 1.f;                // opacity of the legacy layer
   int smoothingMs = 0;            // extra fade on legacy output changes (enhancement)
};

struct FallbackOptions
{
   bool enabled = false;           // Layer 1: generic reactive effects (auto enabled when no pack matches)
};

struct PackMatch
{
   std::vector<std::string> roms;    // exact rom names or prefixes ("afm" matches "afm_113b")
   std::vector<std::string> tables;  // table file names without extension (case insensitive)
   std::vector<std::string> vpsIds;  // Virtual Pinball Spreadsheet ids
};

struct LedFxPack
{
   int formatVersion = 1;
   std::string name;
   std::string author;
   std::string version;
   std::string description;
   PackMatch match;
   Palette palette;                 // pack colors (slots it defines)
   std::vector<std::string> autoSlots; // slots the pack wants filled by automatic color matching
   LegacyOptions legacy;
   FallbackOptions fallback;
   std::vector<EffectSpec> effects;
   std::vector<JsonValue> areaEffects; // DOF style "area" effects (checked at load, run by the layer 0 runtime)
   std::string sourcePath;

   // Match score for a game: 0 = no match, higher = better (exact rom > rom prefix > table name)
   [[nodiscard]] int MatchScore(const std::string& rom, const std::string& tableName, const std::string& vpsId) const;
};

struct ParseReport
{
   std::vector<std::string> warnings;
   std::string error;
};

bool ParseLedFx(const JsonValue& root, LedFxPack& out, ParseReport& report);
bool LoadLedFxFile(const std::string& path, LedFxPack& out, ParseReport& report);

// Packs found in a set of folders (non recursive, *.ledfx.json)
class PackLibrary
{
public:
   void Clear() { m_packs.clear(); }
   // Returns number of packs loaded; problems are reported through the log
   int ScanFolder(const std::string& folder);
   bool AddFile(const std::string& path);
   [[nodiscard]] std::shared_ptr<const LedFxPack> FindBest(const std::string& rom, const std::string& tableName, const std::string& vpsId) const;
   [[nodiscard]] size_t Count() const { return m_packs.size(); }

private:
   std::vector<std::shared_ptr<const LedFxPack>> m_packs;
};

} // namespace teensyfx
