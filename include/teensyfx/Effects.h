// SPDX-License-Identifier: GPL-3.0-or-later
// TeensyFX - procedural effects.
//
// Effects are mostly stateless functions of (time, pixel position, seed), evaluated per pixel of
// the zones they target, and blended into the canvas with their blend mode and opacity.
//
// Built-in types (parameters in docs/ledfx-format.md):
//   solid / flash   constant color
//   pulse           fade in + fade out over the duration (also use fade_in / fade_out)
//   breathe         slow sine intensity
//   strobe          on/off flashing
//   gradient        color -> color2 along an axis
//   wipe            fills from one end to the other
//   comet / chase   a moving head with a fading tail
//   shockwave       expanding ring from a point (zone or cabinet space)
//   sparkle         random twinkling pixels
//   plasma          animated color field between color and color2
//   rainbow         moving hue cycle
//   burst           glow around the event's place on the table
//   fire            flames rising from the bottom / front end
//   meter           a bar filled to a level (fixed, event value, or how many lamps are on)
//   scanner         sweep / converge / diverge / bounce
//   lightning       jagged bolt with re-strikes
//   text            5x7 pixel text on a matrix, scrolling or still
//   fireworks       rockets bursting into falling sparks
//   rain            falling (or rising) drops
#pragma once

#include "teensyfx/Color.h"
#include "teensyfx/Events.h"
#include "teensyfx/Json.h"
#include "teensyfx/Layout.h"
#include "teensyfx/Palette.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace teensyfx {

struct LedFxPack;
struct EffectSpec;

// Composited pixels for the whole layout (index = PixelInfo index)
struct Canvas
{
   std::vector<Color> pixels;
   void Resize(size_t n) { pixels.assign(n, Color::Black()); }
   void Clear() { std::fill(pixels.begin(), pixels.end(), Color::Black()); }
};

// Shared per frame data
struct RenderContext
{
   double time = 0.0;              // engine time, seconds
   float dt = 0.f;                 // seconds since last frame
   const CabinetLayout* layout = nullptr;
   const Palette* palette = nullptr;
   const GameState* state = nullptr;
   float audioLevel = 0.f;         // 0..1 smoothed audio energy (0 when not available)
};

// Per instance data passed to an effect render call
struct EffectFrame
{
   float t = 0.f;                  // seconds since the instance started (scaled by speed)
   float progress = 0.f;           // 0..1 over the duration, 0 for endless instances
   float envelope = 1.f;           // fade in/out * trigger intensity
   float level = 1.f;              // the trigger's intensity alone (event value for "follow" triggers)
   Color color;                    // resolved colors
   Color color2;
   uint32_t seed = 0;              // per instance random seed
   float spotX = 0.5f, spotY = 0.5f; // cabinet position of the instance: the event's place on the table when known
                                     // (placed), else a fixed pixel per event number, else random; used by "burst"
   bool placed = false;
   float acrossMin = 0.f;            // placed: distance from the spot to the nearest LED line of the effect
   const ColorSequence* colors = nullptr; // the effect's color list ("colors"), nullptr = none
   const Palette* palette = nullptr;
   const Color* eventColor = nullptr;
};

// Placed spots: LEDs run in lines along the cabinet sides (x = 0 / 1) and across the back / front (y = 1 / 0).
// 'along' is the distance from the spot along the pixel's line, 'across' the distance from the spot to that line.
inline void PlacedDistance(const PixelInfo& p, float spotX, float spotY, float& along, float& across)
{
   const float side = std::min(p.x, 1.f - p.x);
   const float end = std::min(p.y, 1.f - p.y);
   if (side <= end)
   {
      along = std::abs(p.y - spotY);
      across = std::abs(p.x - spotX);
   }
   else
   {
      along = std::abs(p.x - spotX);
      across = std::abs(p.y - spotY);
   }
}

class Effect
{
public:
   virtual ~Effect() = default;
   // Called once with the spec params; report problems through warnings
   virtual void Configure(const JsonValue& params, std::vector<std::string>& warnings) { (void)params; (void)warnings; }
   // Returns the intensity (0..1, coverage) and color for a pixel. Return alpha 0 to leave the pixel untouched.
   virtual float Shade(const RenderContext& ctx, const EffectFrame& f, const PixelInfo& p, Color& out) const = 0;
   // True when the effect draws the trigger level itself (a meter): its opacity then leaves the level out
   [[nodiscard]] virtual bool UsesLevel() const { return false; }
};

// Creates an effect by type name, nullptr if unknown
std::unique_ptr<Effect> CreateEffect(const std::string& type);
const std::vector<std::string>& EffectTypes();

// Axis helper used by directional effects. "auto": across a matrix (u, left -> right), along a strip
// from its bottom/front end (0) to its top/back end (1), i.e. 1 - v
enum class Axis { Auto, U, V, X, Y };
bool ParseAxis(std::string_view text, Axis& out);
float AxisValue(Axis axis, const PixelInfo& p, const Zone& zone);

} // namespace teensyfx
