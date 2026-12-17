// SPDX-License-Identifier: GPL-3.0-or-later
#include "teensyfx/Palette.h"
#include "teensyfx/Util.h"

#include <utility>

namespace teensyfx {

Palette::Palette()
{
   // Neutral defaults, overridden by packs and automatic color matching
   m_slots["primary"] = Color::FromRGB8(255, 140, 40);   // warm orange
   m_slots["secondary"] = Color::FromRGB8(40, 120, 255); // blue
   m_slots["accent"] = Color::FromRGB8(255, 255, 255);
   m_slots["dominant"] = Color::FromRGB8(255, 140, 40);
   m_slots["background"] = Color::FromRGB8(20, 10, 40);
   m_slots["highlight"] = Color::FromRGB8(255, 230, 180);
}

void Palette::Set(const std::string& slot, const Color& color)
{
   m_slots[ToLower(slot)] = color;
}

std::optional<Color> Palette::Find(std::string_view slot) const
{
   const auto it = m_slots.find(ToLower(slot));
   if (it == m_slots.end())
      return std::nullopt;
   return it->second;
}

Color Palette::Get(std::string_view slot) const
{
   if (auto c = Find(slot)) return *c;
   if (auto c = Find("primary")) return *c;
   return Color::White();
}

void Palette::Merge(const Palette& top)
{
   for (const auto& [k, v] : top.m_slots)
      m_slots[k] = v;
}

std::optional<Color> NamedColor(std::string_view name)
{
   static const std::pair<const char*, Color> colors[] = {
      { "black", Color::FromRGB8(0, 0, 0) },
      { "white", Color::FromRGB8(255, 255, 255) },
      { "red", Color::FromRGB8(255, 0, 0) },
      { "green", Color::FromRGB8(0, 255, 0) },
      { "blue", Color::FromRGB8(0, 0, 255) },
      { "yellow", Color::FromRGB8(255, 255, 0) },
      { "orange", Color::FromRGB8(255, 128, 0) },
      { "dark_orange", Color::FromRGB8(255, 80, 0) },
      { "purple", Color::FromRGB8(128, 0, 255) },
      { "violet", Color::FromRGB8(150, 60, 255) },
      { "magenta", Color::FromRGB8(255, 0, 255) },
      { "pink", Color::FromRGB8(255, 80, 160) },
      { "cyan", Color::FromRGB8(0, 255, 255) },
      { "aqua", Color::FromRGB8(0, 255, 200) },
      { "lime", Color::FromRGB8(160, 255, 0) },
      { "gold", Color::FromRGB8(255, 190, 0) },
      { "amber", Color::FromRGB8(255, 150, 0) },
      { "warm_white", Color::FromRGB8(255, 200, 130) },
      { "cold_white", Color::FromRGB8(200, 220, 255) },
      { "ice", Color::FromRGB8(140, 200, 255) },
   };
   const std::string n = ToLower(name);
   for (const auto& [k, c] : colors)
      if (n == k)
         return c;
   return std::nullopt;
}

bool ColorRef::Parse(std::string_view text, ColorRef& out)
{
   const std::string t = Trim(text);
   if (t == "$event" || (t.rfind("$event.", 0) == 0 && t.size() > 7))
   {
      out = ColorRef();
      out.m_isToken = true;
      out.m_isEvent = true;
      out.m_slot = t.size() > 7 ? ToLower(t.substr(7)) : "primary";
      return true;
   }
   if (t.rfind("$palette.", 0) == 0 && t.size() > 9)
   {
      out.m_isToken = true;
      out.m_slot = ToLower(t.substr(9));
      return true;
   }
   if (auto c = Color::Parse(t))
   {
      out = ColorRef(*c);
      return true;
   }
   if (auto c = NamedColor(t))
   {
      out = ColorRef(*c);
      return true;
   }
   return false;
}

} // namespace teensyfx
