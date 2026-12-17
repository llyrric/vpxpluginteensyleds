// SPDX-License-Identifier: GPL-3.0-or-later
#include "teensyfx/Effects.h"
#include "teensyfx/Util.h"

#include <cmath>
#include <functional>
#include <map>

namespace teensyfx {

namespace {

constexpr float kPi = 3.14159265358979f;

float Fract(float x) { return x - std::floor(x); }
float Smoothstep(float e0, float e1, float x)
{
   const float t = std::clamp((x - e0) / (e1 - e0), 0.f, 1.f);
   return t * t * (3.f - 2.f * t);
}

uint32_t Hash(uint32_t a, uint32_t b, uint32_t c)
{
   uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u ^ (c + 0x165667B1u) * 0xC2B2AE3Du;
   h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
   return h;
}
float Hash01(uint32_t a, uint32_t b, uint32_t c) { return static_cast<float>(Hash(a, b, c) & 0xFFFFFF) / 16777215.f; }

float Param(const JsonValue& p, const char* key, float def) { return p[key].AsFloat(def); }

// Reads "center": [a, b] (or "cx"/"cy")
void ParamPoint(const JsonValue& p, const char* key, float& a, float& b)
{
   const JsonValue& v = p[key];
   if (v.IsArray() && v.Size() >= 2)
   {
      a = v[0].AsFloat(a);
      b = v[1].AsFloat(b);
   }
}

// Period (seconds) used by endless instances of position based effects
float Cycle(const EffectFrame& f, float periodS) { return f.progress > 0.f ? f.progress : Fract(f.t / std::max(0.05f, periodS)); }

class SolidEffect : public Effect
{
public:
   float Shade(const RenderContext&, const EffectFrame& f, const PixelInfo&, Color& out) const override
   {
      out = f.color;
      return 1.f;
   }
};

class PulseEffect : public Effect
{
public:
   float Shade(const RenderContext&, const EffectFrame& f, const PixelInfo&, Color& out) const override
   {
      out = f.color;
      return f.progress > 0.f ? std::sin(kPi * f.progress) : 1.f;
   }
};

class BreatheEffect : public Effect
{
public:
   void Configure(const JsonValue& p, std::vector<std::string>&) override
   {
      m_period = std::max(0.1f, Param(p, "period_ms", 3000.f) / 1000.f);
      m_min = std::clamp(Param(p, "min", 0.15f), 0.f, 1.f);
   }
   float Shade(const RenderContext&, const EffectFrame& f, const PixelInfo&, Color& out) const override
   {
      out = f.color;
      return m_min + (1.f - m_min) * (0.5f - 0.5f * std::cos(2.f * kPi * f.t / m_period));
   }

private:
   float m_period = 3.f, m_min = 0.15f;
};

class StrobeEffect : public Effect
{
public:
   void Configure(const JsonValue& p, std::vector<std::string>&) override
   {
      m_rate = std::max(0.1f, Param(p, "rate_hz", 10.f));
      m_duty = std::clamp(Param(p, "duty", 0.5f), 0.05f, 0.95f);
   }
   float Shade(const RenderContext&, const EffectFrame& f, const PixelInfo&, Color& out) const override
   {
      out = f.color;
      return Fract(f.t * m_rate) < m_duty ? 1.f : 0.f;
   }

private:
   float m_rate = 10.f, m_duty = 0.5f;
};

class AxisEffect : public Effect
{
public:
   void Configure(const JsonValue& p, std::vector<std::string>& warnings) override
   {
      const std::string a = p["axis"].AsString("auto");
      if (!ParseAxis(a, m_axis))
         warnings.push_back("unknown axis '" + a + "', using auto");
      m_reverse = p["reverse"].AsBool(false);
   }

protected:
   float Pos(const RenderContext& ctx, const PixelInfo& p) const
   {
      const float a = AxisValue(m_axis, p, ctx.layout->zones[p.zone]);
      return m_reverse ? 1.f - a : a;
   }
   Axis m_axis = Axis::Auto;
   bool m_reverse = false;
};

class GradientEffect : public AxisEffect
{
public:
   float Shade(const RenderContext& ctx, const EffectFrame& f, const PixelInfo& p, Color& out) const override
   {
      out = Lerp(f.color, f.color2, Pos(ctx, p));
      return 1.f;
   }
};

class WipeEffect : public AxisEffect
{
public:
   void Configure(const JsonValue& p, std::vector<std::string>& w) override
   {
      AxisEffect::Configure(p, w);
      m_from = Param(p, "from", 0.f);
      m_to = Param(p, "to", 1.f);
      m_soft = std::max(0.001f, Param(p, "softness", 0.05f));
      m_period = Param(p, "period_ms", 1000.f) / 1000.f;
   }
   float Shade(const RenderContext& ctx, const EffectFrame& f, const PixelInfo& p, Color& out) const override
   {
      const float head = m_from + (m_to - m_from) * Cycle(f, m_period);
      const float a = Pos(ctx, p);
      out = f.color;
      // Lit between `from` and the head, with a soft edge at the head
      const float d = m_to >= m_from ? head - a : a - head;
      const float inRange = m_to >= m_from ? (a >= m_from - m_soft ? 1.f : 0.f) : (a <= m_from + m_soft ? 1.f : 0.f);
      return inRange * Smoothstep(-m_soft, m_soft, d);
   }

private:
   float m_from = 0.f, m_to = 1.f, m_soft = 0.05f, m_period = 1.f;
};

class CometEffect : public AxisEffect
{
public:
   void Configure(const JsonValue& p, std::vector<std::string>& w) override
   {
      AxisEffect::Configure(p, w);
      m_from = Param(p, "from", 0.f);
      m_to = Param(p, "to", 1.f);
      m_length = std::max(0.01f, Param(p, "length", 0.25f));
      m_head = std::max(0.002f, Param(p, "head", 0.03f));
      m_count = std::clamp(p["count"].AsInt(1), 1, 32);
      m_period = Param(p, "period_ms", 1200.f) / 1000.f;
   }
   float Shade(const RenderContext& ctx, const EffectFrame& f, const PixelInfo& p, Color& out) const override
   {
      const float a = Pos(ctx, p);
      const float dir = m_to >= m_from ? 1.f : -1.f;
      const float span = std::abs(m_to - m_from) + m_length; // let the tail leave the strip
      const float base = Cycle(f, m_period);
      float best = 0.f;
      for (int i = 0; i < m_count; i++)
      {
         const float c = Fract(base + static_cast<float>(i) / static_cast<float>(m_count));
         const float headPos = m_from + dir * (c * span);
         const float d = (headPos - a) * dir; // > 0: behind the head (tail)
         float v;
         if (d < 0.f)
            v = std::exp(-(d * d) / (m_head * m_head));
         else
         {
            const float tail = std::max(0.f, 1.f - d / m_length);
            v = std::max(tail * tail, std::exp(-(d * d) / (m_head * m_head)));
         }
         best = std::max(best, v);
      }
      out = Lerp(f.color2.Max() > 0.f ? f.color2 : f.color, f.color, std::min(1.f, best * 1.5f)); // head color, tail tinted by color2
      return best;
   }

private:
   float m_from = 0.f, m_to = 1.f, m_length = 0.25f, m_head = 0.03f, m_period = 1.2f;
   int m_count = 1;
};

class ShockwaveEffect : public Effect
{
public:
   void Configure(const JsonValue& p, std::vector<std::string>&) override
   {
      m_cabinet = IEquals(p["space"].AsString("zone"), "cabinet");
      ParamPoint(p, "center", m_cx, m_cy);
      m_radius = std::max(0.05f, Param(p, "radius", 1.f));
      m_width = std::max(0.005f, Param(p, "width", 0.08f));
      m_fill = std::clamp(Param(p, "fill", 0.f), 0.f, 1.f);
      m_period = Param(p, "period_ms", 1000.f) / 1000.f;
   }
   float Shade(const RenderContext& ctx, const EffectFrame& f, const PixelInfo& p, Color& out) const override
   {
      float d;
      if (m_cabinet)
         d = std::hypot(p.x - m_cx, p.y - m_cy);
      else
      {
         // Aspect correct distance inside the zone, normalized to its longest side
         const Zone& z = ctx.layout->zones[p.zone];
         const float w = static_cast<float>(std::max(1, z.width - 1)), h = static_cast<float>(std::max(1, z.height - 1));
         const float m = std::max(w, h);
         d = std::hypot((p.u - m_cx) * w / m, (p.v - m_cy) * h / m);
      }
      const float r = Cycle(f, m_period) * m_radius;
      const float ring = std::exp(-((d - r) * (d - r)) / (m_width * m_width));
      const float inside = d < r ? m_fill : 0.f;
      out = Lerp(f.color2.Max() > 0.f ? f.color2 : f.color, f.color, ring);
      return std::max(ring, inside) * (1.f - 0.6f * Cycle(f, m_period));
   }

private:
   bool m_cabinet = false;
   float m_cx = 0.5f, m_cy = 0.5f, m_radius = 1.f, m_width = 0.08f, m_fill = 0.f, m_period = 1.f;
};

class SparkleEffect : public Effect
{
public:
   void Configure(const JsonValue& p, std::vector<std::string>&) override
   {
      m_density = std::clamp(Param(p, "density", 0.08f), 0.f, 1.f);
      m_rate = std::max(0.1f, Param(p, "rate_hz", 6.f));
   }
   float Shade(const RenderContext&, const EffectFrame& f, const PixelInfo& p, Color& out) const override
   {
      // Each pixel has its own phase so sparkles do not all change at once
      const uint32_t pix = static_cast<uint32_t>(p.zone) * 65536u + p.py * 256u + p.px;
      const float phase = Hash01(f.seed, pix, 0xA5A5u);
      const float tt = f.t * m_rate + phase;
      const uint32_t cell = static_cast<uint32_t>(std::floor(tt));
      if (Hash01(f.seed, pix, cell) >= m_density)
         return 0.f;
      const float life = 1.f - Fract(tt);
      out = Lerp(f.color, f.color2.Max() > 0.f ? f.color2 : f.color, Hash01(f.seed + 7u, pix, cell));
      return life * life;
   }

private:
   float m_density = 0.08f, m_rate = 6.f;
};

class PlasmaEffect : public Effect
{
public:
   void Configure(const JsonValue& p, std::vector<std::string>&) override
   {
      m_scale = std::max(0.1f, Param(p, "scale", 2.f));
      m_cabinet = IEquals(p["space"].AsString("cabinet"), "cabinet");
   }
   float Shade(const RenderContext&, const EffectFrame& f, const PixelInfo& p, Color& out) const override
   {
      const float x = (m_cabinet ? p.x : p.u) * m_scale * 2.f * kPi;
      const float y = (m_cabinet ? p.y : p.v) * m_scale * 2.f * kPi;
      const float t = f.t;
      const float v = std::sin(x + t * 1.3f) + std::sin(y * 1.2f - t * 0.9f) + std::sin((x + y) * 0.6f + t * 0.7f) + std::sin(std::hypot(x - 3.f, y - 2.f) * 0.8f - t * 1.7f);
      out = Lerp(f.color, f.color2, 0.5f + 0.125f * v);
      return 1.f;
   }

private:
   float m_scale = 2.f;
   bool m_cabinet = true;
};

class RainbowEffect : public AxisEffect
{
public:
   void Configure(const JsonValue& p, std::vector<std::string>& w) override
   {
      AxisEffect::Configure(p, w);
      m_scale = Param(p, "scale", 1.f);
      m_hz = Param(p, "speed_hz", 0.3f);
      m_sat = std::clamp(Param(p, "saturation", 1.f), 0.f, 1.f);
   }
   float Shade(const RenderContext& ctx, const EffectFrame& f, const PixelInfo& p, Color& out) const override
   {
      out = Color::FromHSV(Pos(ctx, p) * m_scale - f.t * m_hz, m_sat, 1.f);
      return 1.f;
   }

private:
   float m_scale = 1.f, m_hz = 0.3f, m_sat = 1.f;
};

// A glow around the instance's spot (cabinet space): the spot comes from the event number, so each
// solenoid / switch lights its own place, or is random for other triggers
class BurstEffect : public Effect
{
public:
   void Configure(const JsonValue& p, std::vector<std::string>&) override
   {
      m_radius = std::max(0.005f, Param(p, "radius", 0.1f));
      m_grow = std::max(0.f, Param(p, "grow", 0.5f));
      m_core = std::clamp(Param(p, "core", 0.25f), 0.f, 0.95f);
      m_reach = std::max(0.01f, Param(p, "reach", 0.5f));
   }
   float Shade(const RenderContext&, const EffectFrame& f, const PixelInfo& p, Color& out) const override
   {
      const float r = m_radius * (1.f + m_grow * f.progress);
      float d, side = 1.f;
      if (f.placed)
      {
         // at the event's place on the table: along each LED line at the spot, full on the nearest line,
         // fading on lines farther away (an element in the middle lights both side rails)
         float across;
         PlacedDistance(p, f.spotX, f.spotY, d, across);
         side = 1.f - std::clamp((across - f.acrossMin) / m_reach, 0.f, 1.f);
         if (side <= 0.f)
            return 0.f;
      }
      else
         d = std::hypot(p.x - f.spotX, p.y - f.spotY);
      if (d >= r)
         return 0.f;
      const float k = d <= r * m_core ? 1.f : 1.f - (d - r * m_core) / (r * (1.f - m_core)); // 1 at the core, 0 at the edge
      out = f.color2.Max() > 0.f ? Lerp(f.color2, f.color, k) : f.color;
      return k * k * (3.f - 2.f * k) * side;
   }

private:
   float m_radius = 0.1f, m_grow = 0.5f, m_core = 0.25f, m_reach = 0.5f;
};

using Factory = std::function<std::unique_ptr<Effect>()>;

const std::map<std::string, Factory>& Registry()
{
   static const std::map<std::string, Factory> registry = {
      { "solid", [] { return std::make_unique<SolidEffect>(); } },
      { "flash", [] { return std::make_unique<SolidEffect>(); } },
      { "pulse", [] { return std::make_unique<PulseEffect>(); } },
      { "breathe", [] { return std::make_unique<BreatheEffect>(); } },
      { "strobe", [] { return std::make_unique<StrobeEffect>(); } },
      { "gradient", [] { return std::make_unique<GradientEffect>(); } },
      { "wipe", [] { return std::make_unique<WipeEffect>(); } },
      { "comet", [] { return std::make_unique<CometEffect>(); } },
      { "chase", [] { return std::make_unique<CometEffect>(); } },
      { "shockwave", [] { return std::make_unique<ShockwaveEffect>(); } },
      { "sparkle", [] { return std::make_unique<SparkleEffect>(); } },
      { "plasma", [] { return std::make_unique<PlasmaEffect>(); } },
      { "rainbow", [] { return std::make_unique<RainbowEffect>(); } },
      { "burst", [] { return std::make_unique<BurstEffect>(); } },
   };
   return registry;
}

} // namespace

std::unique_ptr<Effect> CreateEffect(const std::string& type)
{
   const auto& r = Registry();
   const auto it = r.find(ToLower(type));
   return it == r.end() ? nullptr : it->second();
}

const std::vector<std::string>& EffectTypes()
{
   static const std::vector<std::string> types = []
   {
      std::vector<std::string> t;
      for (const auto& [k, v] : Registry())
         t.push_back(k);
      return t;
   }();
   return types;
}

bool ParseAxis(std::string_view text, Axis& out)
{
   const std::string s = ToLower(text);
   if (s == "auto") out = Axis::Auto;
   else if (s == "u") out = Axis::U;
   else if (s == "v") out = Axis::V;
   else if (s == "x") out = Axis::X;
   else if (s == "y") out = Axis::Y;
   else return false;
   return true;
}

float AxisValue(Axis axis, const PixelInfo& p, const Zone& zone)
{
   switch (axis)
   {
   case Axis::U: return p.u;
   case Axis::V: return p.v;
   case Axis::X: return p.x;
   case Axis::Y: return p.y;
   case Axis::Auto:
   default:
      // Across a matrix (left -> right); along a strip from its bottom/front end (0) to its top/back end (1)
      return zone.IsMatrix() || zone.height == 1 ? p.u : 1.f - p.v;
   }
}

} // namespace teensyfx
