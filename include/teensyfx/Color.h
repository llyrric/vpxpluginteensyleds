// SPDX-License-Identifier: GPL-3.0-or-later
// TeensyFX - linear RGB color type and blending helpers
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>

namespace teensyfx {

// Linear-light RGB color, components nominally in [0..1] (may exceed 1 while compositing)
struct Color
{
   float r = 0.f, g = 0.f, b = 0.f;

   constexpr Color() = default;
   constexpr Color(float r_, float g_, float b_) : r(r_), g(g_), b(b_) { }

   constexpr Color operator+(const Color& o) const { return { r + o.r, g + o.g, b + o.b }; }
   constexpr Color operator-(const Color& o) const { return { r - o.r, g - o.g, b - o.b }; }
   constexpr Color operator*(float s) const { return { r * s, g * s, b * s }; }
   constexpr Color operator*(const Color& o) const { return { r * o.r, g * o.g, b * o.b }; }
   Color& operator+=(const Color& o) { r += o.r; g += o.g; b += o.b; return *this; }
   Color& operator*=(float s) { r *= s; g *= s; b *= s; return *this; }

   [[nodiscard]] float Max() const { return std::max({ r, g, b }); }
   [[nodiscard]] float Luma() const { return 0.2126f * r + 0.7152f * g + 0.0722f * b; }
   [[nodiscard]] Color Clamped() const { return { std::clamp(r, 0.f, 1.f), std::clamp(g, 0.f, 1.f), std::clamp(b, 0.f, 1.f) }; }

   static constexpr Color Black() { return { 0.f, 0.f, 0.f }; }
   static constexpr Color White() { return { 1.f, 1.f, 1.f }; }

   // 8 bit sRGB-ish authoring values (as written in configs) to linear-ish working space.
   // TeensyFX keeps authored values as-is and applies the output gamma at the very end, like DOF does,
   // so authored colors look the same as in DOF configs.
   static constexpr Color FromRGB8(uint8_t r, uint8_t g, uint8_t b) { return { r / 255.f, g / 255.f, b / 255.f }; }

   // Hue in [0..1), saturation and value in [0..1]
   static Color FromHSV(float h, float s, float v);
   void ToHSV(float& h, float& s, float& v) const;

   // "#rgb", "#rrggbb", "rrggbb", "rgb(r,g,b)" (0..255) - returns nullopt when not a literal color
   static std::optional<Color> Parse(std::string_view text);
};

inline Color Lerp(const Color& a, const Color& b, float t) { return a + (b - a) * t; }

enum class BlendMode
{
   Normal,   // alpha blend: dst = dst*(1-a) + src*a
   Add,      // dst = dst + src*a
   Max,      // dst = max(dst, src*a) per component (DOF-like "highest wins")
   Multiply, // dst = dst * lerp(1, src, a)
   Screen,   // dst = 1 - (1-dst)*(1-src*a)
};

std::optional<BlendMode> ParseBlendMode(std::string_view text);
const char* BlendModeName(BlendMode mode);

// Blend a source color with coverage/opacity alpha onto a destination
inline Color Blend(BlendMode mode, const Color& dst, const Color& src, float alpha)
{
   if (alpha <= 0.f)
      return dst;
   switch (mode)
   {
   case BlendMode::Add: return dst + src * alpha;
   case BlendMode::Max: return { std::max(dst.r, src.r * alpha), std::max(dst.g, src.g * alpha), std::max(dst.b, src.b * alpha) };
   case BlendMode::Multiply: return dst * Lerp(Color::White(), src, alpha);
   case BlendMode::Screen:
   {
      const Color s = src * alpha;
      return { 1.f - (1.f - dst.r) * (1.f - s.r), 1.f - (1.f - dst.g) * (1.f - s.g), 1.f - (1.f - dst.b) * (1.f - s.b) };
   }
   case BlendMode::Normal:
   default: return Lerp(dst, src, std::min(alpha, 1.f));
   }
}

} // namespace teensyfx
