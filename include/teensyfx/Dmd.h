// SPDX-License-Identifier: GPL-3.0-or-later
// TeensyFX - DMD frame analysis: live colors and reactions from the display VPX shows (PinMAME DMD,
// Serum / VNI colorized frames, FlexDMD, LCDs).
//
// The analyzer looks at every new frame of the selected display source and produces:
//  - reaction events: "dmd_scene" (the picture changed a lot: a cut or a fast fade to another scene) and
//    "dmd_flash" (the picture suddenly got much brighter). Their value (1..255) is the strength.
//  - live colors: the two main hues of a colorized display, smoothed over
//    about a second, with a weight that fades to 0 when the display has no colors or stops updating.
//    The engine puts the main color in the palette's "accent" slot and the second one in "highlight".
// Monochrome displays give reactions but no colors.
#pragma once

#include "teensyfx/Color.h"
#include "teensyfx/Events.h"

#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace teensyfx {

// Synthetic event keys (type 'X'), usable in pack triggers by name
constexpr EventKey kDmdSceneEvent = MakeEventKey('X', 1);  // "dmd_scene"
constexpr EventKey kDmdFlashEvent = MakeEventKey('X', 2);  // "dmd_flash"

enum class DmdFormat
{
   Lum32F,   // float linear luminance per dot
   Srgb888,  // 3 bytes per dot
   Srgb565,  // packed uint16 per dot
};

// One frame of a display source, as given by the source (not copied)
struct DmdFrameView
{
   unsigned int width = 0;
   unsigned int height = 0;
   DmdFormat format = DmdFormat::Lum32F;
   const void* data = nullptr;
   unsigned int frameId = 0;
   uint64_t sourceId = 0;
   bool colorizer = false;   // the source replaces another display (Serum / VNI colorization)
};

struct DmdStats
{
   uint64_t frames = 0;      // frames analyzed
   uint64_t scenes = 0;      // dmd_scene events
   uint64_t flashes = 0;     // dmd_flash events
   bool colorized = false;   // the source gave colors at some point
   unsigned int width = 0, height = 0;
   std::string format;
};

class DmdAnalyzer
{
public:
   DmdAnalyzer() { Reset(); }
   void Reset();

   // Analyzes a frame; does nothing if it is the frame seen last time (same source and frame id)
   void Feed(const DmdFrameView& frame, double now);
   // Once per engine frame, after Feed: color smoothing, fades the colors out when no frames come.
   // Moves the reaction events found since the last call into events (key, value), each followed by a release (value 0).
   void Tick(double now, std::vector<std::pair<EventKey, int>>& events);

   // Live colors (valid when ColorWeight() > 0)
   [[nodiscard]] Color MainColor() const { return m_accentOut; }    // the strongest hue
   [[nodiscard]] Color SecondColor() const { return m_highlightOut; } // the next hue at least 45 degrees away, else a neighbouring hue
   // 0..1: how much the live colors should replace the palette's (0 = no colorized display)
   [[nodiscard]] float ColorWeight() const { return m_weight; }
   [[nodiscard]] const DmdStats& Stats() const { return m_stats; }

   // Tuning (defaults suit 128x32 PinMAME / Serum frames)
   float sceneThreshold = 0.07f;  // minimum mean luminance change of the 32x8 grid against the recent picture
   float sceneContrast = 2.5f;    // ... and this many times the usual change (busy animations need more)
   float flashThreshold = 0.18f;  // mean luminance jump over the recent mean
   double sceneCooldown = 0.35;   // seconds
   double flashCooldown = 0.25;

private:
   static constexpr int kGridW = 32, kGridH = 8, kHues = 24;
   struct HueBin { float weight = 0.f; float r = 0.f, g = 0.f, b = 0.f; };

   void UpdateColors(const std::array<HueBin, kHues>& frameBins, float alpha);

   uint64_t m_lastSource = 0;
   unsigned int m_lastFrameId = 0;
   bool m_haveFrame = false;
   double m_lastFeed = -1.0;       // last Feed call (source present)
   double m_lastFrameTime = -1.0;  // last new frame
   double m_lastTick = -1.0;

   std::array<float, kGridW * kGridH> m_ref {};   // recent picture (luminance grid, ~150 ms smoothing)
   float m_avgDiff = 0.f;                         // usual grid change
   float m_slowLum = 0.f;                         // recent mean luminance (~0.5 s)
   bool m_sceneArmed = true, m_flashArmed = true;
   double m_lastScene = -10.0, m_lastFlash = -10.0;
   std::vector<std::pair<EventKey, int>> m_pending;

   std::array<HueBin, kHues> m_bins {};           // smoothed hue histogram (~0.6 s)
   uint32_t m_hueGroupsSeen = 0;                  // 8 coarse hue groups seen with real coverage
   bool m_colorizer = false;
   bool m_colorFormat = false;
   bool m_colorsValid = false;
   Color m_accentTarget, m_highlightTarget;
   Color m_accentOut, m_highlightOut;
   float m_weight = 0.f;

   DmdStats m_stats;
};

} // namespace teensyfx
