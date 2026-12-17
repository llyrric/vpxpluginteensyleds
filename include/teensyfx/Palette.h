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

} // namespace teensyfx
