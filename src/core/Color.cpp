// SPDX-License-Identifier: GPL-3.0-or-later
#include "teensyfx/Color.h"

#include <cctype>
#include <cstdio>
#include <string>

namespace teensyfx {

Color Color::FromHSV(float h, float s, float v)
{
   h = h - std::floor(h);
   const float hh = h * 6.f;
   const int i = static_cast<int>(hh) % 6;
   const float f = hh - std::floor(hh);
   const float p = v * (1.f - s), q = v * (1.f - s * f), t = v * (1.f - s * (1.f - f));
   switch (i)
   {
   case 0: return { v, t, p };
   case 1: return { q, v, p };
   case 2: return { p, v, t };
   case 3: return { p, q, v };
   case 4: return { t, p, v };
   default: return { v, p, q };
   }
}

void Color::ToHSV(float& h, float& s, float& v) const
{
   const float mx = std::max({ r, g, b }), mn = std::min({ r, g, b });
   const float d = mx - mn;
   v = mx;
   s = mx > 0.f ? d / mx : 0.f;
   if (d <= 0.f) { h = 0.f; return; }
   if (mx == r) h = (g - b) / d + (g < b ? 6.f : 0.f);
   else if (mx == g) h = (b - r) / d + 2.f;
   else h = (r - g) / d + 4.f;
   h /= 6.f;
}

static int HexDigit(char c)
{
   if (c >= '0' && c <= '9') return c - '0';
   if (c >= 'a' && c <= 'f') return c - 'a' + 10;
   if (c >= 'A' && c <= 'F') return c - 'A' + 10;
   return -1;
}

std::optional<Color> Color::Parse(std::string_view text)
{
   while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
   while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
   if (text.empty())
      return std::nullopt;
   if (text.size() > 4 && (text.substr(0, 4) == "rgb(" || text.substr(0, 4) == "RGB(") && text.back() == ')')
   {
      std::string inner(text.substr(4, text.size() - 5));
      int vals[3] = {};
      if (sscanf(inner.c_str(), "%d , %d , %d", &vals[0], &vals[1], &vals[2]) != 3)
         return std::nullopt;
      return FromRGB8(static_cast<uint8_t>(std::clamp(vals[0], 0, 255)), static_cast<uint8_t>(std::clamp(vals[1], 0, 255)), static_cast<uint8_t>(std::clamp(vals[2], 0, 255)));
   }
   if (text.front() == '#')
      text.remove_prefix(1);
   for (char c : text)
      if (HexDigit(c) < 0)
         return std::nullopt;
   if (text.size() == 3)
      return Color(HexDigit(text[0]) * 17 / 255.f, HexDigit(text[1]) * 17 / 255.f, HexDigit(text[2]) * 17 / 255.f);
   if (text.size() == 6 || text.size() == 8) // #rrggbb or DOF style #rrggbbaa (alpha ignored)
      return FromRGB8(static_cast<uint8_t>(HexDigit(text[0]) * 16 + HexDigit(text[1])), static_cast<uint8_t>(HexDigit(text[2]) * 16 + HexDigit(text[3])),
         static_cast<uint8_t>(HexDigit(text[4]) * 16 + HexDigit(text[5])));
   return std::nullopt;
}

std::optional<BlendMode> ParseBlendMode(std::string_view text)
{
   std::string s(text);
   for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
   if (s == "normal" || s == "alpha" || s == "over") return BlendMode::Normal;
   if (s == "add" || s == "additive") return BlendMode::Add;
   if (s == "max" || s == "lighten") return BlendMode::Max;
   if (s == "multiply") return BlendMode::Multiply;
   if (s == "screen") return BlendMode::Screen;
   return std::nullopt;
}

const char* BlendModeName(BlendMode mode)
{
   switch (mode)
   {
   case BlendMode::Normal: return "normal";
   case BlendMode::Add: return "add";
   case BlendMode::Max: return "max";
   case BlendMode::Multiply: return "multiply";
   case BlendMode::Screen: return "screen";
   }
   return "normal";
}

} // namespace teensyfx
