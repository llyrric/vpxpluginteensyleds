// SPDX-License-Identifier: GPL-3.0-or-later
// TeensyFX - color palettes and "$palette.*" tokens.
//
// Standard slots (always resolvable, with defaults):
//   primary, secondary, accent, dominant, background, highlight
// A pack may define these and any extra named slots. Slots can also be filled at runtime by
// automatic color matching (colorized DMD frames, backglass art), in which case they are
// layered: runtime auto colors < pack colors (unless the pack asks for "auto" on a slot).
#pragma once

#include "teensyfx/Color.h"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <cmath>

namespace teensyfx {

class Palette
{
public:
   Palette();

   void Set(const std::string& slot, const Color& color);
   [[nodiscard]] std::optional<Color> Find(std::string_view slot) const;
   // Resolves a slot, falling back to primary, then white
   [[nodiscard]] Color Get(std::string_view slot) const;
   // Overlay: slots of `top` replace ours
   void Merge(const Palette& top);
   [[nodiscard]] const std::map<std::string, Color, std::less<>>& Slots() const { return m_slots; }

private:
   std::map<std::string, Color, std::less<>> m_slots;
};

// Named colors (DOF config tool color names + CSS basics), case insensitive
std::optional<Color> NamedColor(std::string_view name);

// A color reference as written in packs: literal ("#ff8000", "red"), token ("$palette.accent") or the color of
// the element where the event happened ("$event", falling back to $palette.primary, or "$event.<slot>")
class ColorRef
{
public:
   ColorRef() = default;
   explicit ColorRef(const Color& c) : m_literal(c) { }
   // Returns false if the text is neither a literal color nor a palette token
   static bool Parse(std::string_view text, ColorRef& out);

   // eventColor: the color of the element where the event happened, for "$event" references (nullptr = none)
   [[nodiscard]] Color Resolve(const Palette& palette, const Color* eventColor = nullptr) const
   {
      if (m_isEvent && eventColor)
         return *eventColor;
      return m_isToken ? palette.Get(m_slot) : m_literal;
   }
   [[nodiscard]] bool IsEvent() const { return m_isEvent; }
   [[nodiscard]] bool IsToken() const { return m_isToken; }
   [[nodiscard]] const std::string& Slot() const { return m_slot; }

private:
   bool m_isToken = false;
   bool m_isEvent = false; // "$event" / "$event.<slot>": the event element color, else the palette slot
   std::string m_slot;
   Color m_literal = Color::White();
};


// A list of colors an effect fades through over time ("colors": [...] in packs): each color holds for holdMs,
// then fades to the next over fadeMs; looping goes back from the last to the first.
struct ColorSequence
{
   std::vector<ColorRef> colors;
   float fadeMs = 1000.f;
   float holdMs = 0.f;
   bool loop = false;

   [[nodiscard]] bool Empty() const { return colors.empty(); }
   // Color at `ms` after the instance started
   [[nodiscard]] Color At(double ms, const Palette& palette, const Color* eventColor) const
   {
      const size_t n = colors.size();
      if (n == 0)
         return Color::Black();
      if (n == 1 || ms <= 0.0)
         return colors[0].Resolve(palette, eventColor);
      const double step = static_cast<double>(holdMs) + static_cast<double>(fadeMs);
      if (step <= 0.0)
         return colors[0].Resolve(palette, eventColor);
      double m = ms;
      if (loop)
         m = std::fmod(ms, step * static_cast<double>(n));
      size_t i = static_cast<size_t>(m / step);
      if (!loop && i >= n - 1)
         return colors[n - 1].Resolve(palette, eventColor);
      const double r = m - static_cast<double>(i) * step;
      i %= n;
      const Color a = colors[i].Resolve(palette, eventColor);
      if (r <= holdMs || fadeMs <= 0.f)
         return a;
      const Color b = colors[(i + 1) % n].Resolve(palette, eventColor);
      return Lerp(a, b, static_cast<float>((r - holdMs) / fadeMs));
   }
};
} // namespace teensyfx
