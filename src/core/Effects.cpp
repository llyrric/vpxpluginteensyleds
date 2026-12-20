// SPDX-License-Identifier: GPL-3.0-or-later
#include "teensyfx/Effects.h"
#include "teensyfx/PixelFont.h"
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
   float Shade(const RenderContext& ctx, const EffectFrame& f, const PixelInfo& p, Color& out) const override
   {
      const float r = m_radius * (1.f + m_grow * f.progress);
      float d, side = 1.f;
      const Zone& z = ctx.layout->zones[p.zone];
      if (z.IsMatrix())
      {
         // a round glow on the matrix as a small map of the table: the column from the element's left / right
         // position, the row from how far back it is (back of the table = top row)
         const float cols = static_cast<float>(std::max(1, z.width - 1));
         const float spotCol = std::clamp((f.spotX - z.placement.x0) / (z.placement.x1 - z.placement.x0 != 0.f ? z.placement.x1 - z.placement.x0 : 1.f), 0.f, 1.f) * cols;
         // unplaced events: a row picked from the spot, so the same event always glows in the same place
         const float spotRow = (f.placed ? 1.f - std::clamp(f.spotY, 0.f, 1.f) : 0.15f + 0.7f * Hash01(static_cast<uint32_t>(f.spotX * 4096.f), 7u, 3u)) * static_cast<float>(z.height - 1);
         d = std::hypot(static_cast<float>(p.px) - spotCol, static_cast<float>(p.py) - spotRow) / cols;
      }
      else if (f.placed)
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

// ---------------------------------------------------------------------------
// Effects for the rails (strips) and the back matrix

float Noise1(float x, uint32_t seed)
{
   const float i = std::floor(x);
   const float t = x - i;
   const uint32_t n = static_cast<uint32_t>(static_cast<int32_t>(i));
   const float s = t * t * (3.f - 2.f * t);
   return Hash01(seed, n, 0x51u) * (1.f - s) + Hash01(seed, n + 1u, 0x51u) * s;
}

float Noise2(float x, float y, uint32_t seed)
{
   const float ix = std::floor(x), iy = std::floor(y);
   const float tx = x - ix, ty = y - iy;
   const uint32_t nx = static_cast<uint32_t>(static_cast<int32_t>(ix)), ny = static_cast<uint32_t>(static_cast<int32_t>(iy));
   const float sx = tx * tx * (3.f - 2.f * tx), sy = ty * ty * (3.f - 2.f * ty);
   const float a = Hash01(seed, nx, ny), b = Hash01(seed, nx + 1u, ny);
   const float c = Hash01(seed, nx, ny + 1u), d = Hash01(seed, nx + 1u, ny + 1u);
   return (a * (1.f - sx) + b * sx) * (1.f - sy) + (c * (1.f - sx) + d * sx) * sy;
}

// Height of a pixel from the bottom (matrix) or the front end (strip): 0..1
float Height(const PixelInfo& p) { return 1.f - p.v; }

// Number of LEDs along the height of the pixel's zone (rows of a matrix, LEDs of a strip)
int Rows(const Zone& z) { return std::max(1, z.height); }

// Flames rising from the bottom of a matrix or the front end of a strip
class FireEffect : public Effect
{
public:
   void Configure(const JsonValue& p, std::vector<std::string>&) override
   {
      m_height = std::clamp(Param(p, "height", 0.7f), 0.05f, 2.f);
      m_speed = std::max(0.f, Param(p, "speed", 1.2f));
      m_scale = std::max(0.1f, Param(p, "scale", 1.f));
   }
   float Shade(const RenderContext& ctx, const EffectFrame& f, const PixelInfo& p, Color& out) const override
   {
      const Zone& z = ctx.layout->zones[p.zone];
      const float h = Height(p);
      // across: matrix columns in units of its height; each strip gets its own flames
      const float x = z.IsMatrix() ? static_cast<float>(p.px) / static_cast<float>(std::max(1, z.height - 1)) : static_cast<float>(p.zone) * 5.3f;
      const float rise = f.t * m_speed;
      const float n = 0.65f * Noise2(x * 2.5f * m_scale, (h - rise) * 3.f * m_scale, f.seed) + 0.35f * Noise2(x * 6.f * m_scale, (h - rise * 1.7f) * 8.f * m_scale, f.seed + 1u);
      const float base = 1.f - h / m_height;
      const float heat = std::clamp(base * 1.15f + (n - 0.5f) * 1.1f, 0.f, 1.f);
      if (heat <= 0.f)
         return 0.f;
      const Color hot = f.color.Max() > 0.f ? f.color : Color(1.f, 0.45f, 0.f);
      const Color ember = f.color2.Max() > 0.f ? f.color2 : Color(hot.r * 0.8f, hot.g * 0.12f, hot.b * 0.1f);
      const Color white(1.f, 0.85f, 0.45f);
      if (heat < 0.35f)
      {
         out = ember;
         return heat / 0.35f;
      }
      out = heat < 0.75f ? Lerp(ember, hot, (heat - 0.35f) / 0.4f) : Lerp(hot, white, (heat - 0.75f) / 0.25f);
      return 1.f;
   }

private:
   float m_height = 0.7f, m_speed = 1.2f, m_scale = 1.f;
};

// A bar filled up to a level: fixed, the trigger's value ("follow" triggers), or how many of a list of
// events are on (lamps showing progress toward a jackpot)
class MeterEffect : public AxisEffect
{
public:
   void Configure(const JsonValue& p, std::vector<std::string>& w) override
   {
      AxisEffect::Configure(p, w);
      const JsonValue& level = p["level"];
      if (level.IsNumber())
      {
         m_source = Source::Fixed;
         m_level = std::clamp(level.AsFloat(1.f), 0.f, 1.f);
      }
      else if (IEquals(level.AsString("value"), "count"))
      {
         m_source = Source::Count;
         for (const std::string& e : Split(p["events"].AsString(""), '|'))
            if (const auto key = ParseEventKey(Trim(e)))
               m_events.push_back(*key);
         if (m_events.empty())
            w.push_back("meter: \"level\": \"count\" needs \"events\": \"L41|L42|L43\"");
      }
      else
      {
         m_source = Source::Value;
         if (!IEquals(level.AsString("value"), "value"))
            w.push_back("meter: level must be a number, \"value\" or \"count\"");
      }
      m_fillMs = std::max(0.f, Param(p, "fill_ms", 300.f));
      m_track = std::clamp(Param(p, "track", 0.f), 0.f, 1.f);
      m_soft = std::max(0.001f, Param(p, "softness", 0.02f));
      m_tip = p["tip"].AsBool(true);
      m_fullFlash = p["full_flash"].AsBool(true);
   }
   [[nodiscard]] bool UsesLevel() const override { return m_source == Source::Value; }
   float Shade(const RenderContext& ctx, const EffectFrame& f, const PixelInfo& p, Color& out) const override
   {
      float level = m_level;
      if (m_source == Source::Value)
         level = f.level;
      else if (m_source == Source::Count)
      {
         int on = 0;
         if (ctx.state)
            for (EventKey k : m_events)
               on += ctx.state->Level(k) > 0.f ? 1 : 0;
         level = m_events.empty() ? 0.f : static_cast<float>(on) / static_cast<float>(m_events.size());
      }
      if (m_fillMs > 0.f)
         level *= std::min(1.f, f.t * 1000.f / m_fillMs);
      const float a = Pos(ctx, p);
      const float lit = Smoothstep(-m_soft, m_soft, level - a);
      out = f.color2.Max() > 0.f ? Lerp(f.color, f.color2, a) : f.color;
      if (lit <= 0.f)
         return m_track;
      // a bright tip at the level (2 LEDs), and the whole bar flashes while it is full
      const Zone& z = ctx.layout->zones[p.zone];
      const bool alongV = m_axis == Axis::V || m_axis == Axis::Y || (m_axis == Axis::Auto && !z.IsMatrix() && z.height > 1);
      const float leds = static_cast<float>(alongV ? Rows(z) : z.width);
      const float tipLen = 2.f / std::max(2.f, leds);
      float bright = 0.75f;
      if (m_tip && level < 0.999f && a > level - tipLen)
         bright = 1.f, out = Lerp(out, Color(1.f, 1.f, 1.f), 0.45f);
      if (m_fullFlash && level >= 0.999f)
         bright = Fract(f.t * 4.f) < 0.5f ? 1.f : 0.45f;
      return std::max(lit * bright, m_track);
   }

private:
   enum class Source { Value, Fixed, Count };
   Source m_source = Source::Value;
   float m_level = 1.f, m_fillMs = 300.f, m_track = 0.f, m_soft = 0.02f;
   bool m_tip = true, m_fullFlash = true;
   std::vector<EventKey> m_events;
};

// Moving lights: "sweep" back and forth, "converge" from both ends to the middle, "diverge" from the middle
// to the ends, "bounce" (a dropped ball bouncing to rest)
class ScannerEffect : public AxisEffect
{
public:
   void Configure(const JsonValue& p, std::vector<std::string>& w) override
   {
      AxisEffect::Configure(p, w);
      const std::string mode = ToLower(p["mode"].AsString("sweep"));
      if (mode == "converge") m_mode = Mode::Converge;
      else if (mode == "diverge") m_mode = Mode::Diverge;
      else if (mode == "bounce") m_mode = Mode::Bounce;
      else
      {
         m_mode = Mode::Sweep;
         if (mode != "sweep")
            w.push_back("scanner: mode must be sweep, converge, diverge or bounce");
      }
      m_period = std::max(0.05f, Param(p, "period_ms", m_mode == Mode::Bounce ? 600.f : 1500.f) / 1000.f);
      m_length = std::max(0.f, Param(p, "length", 0.15f));
      m_head = std::max(0.003f, Param(p, "head", 0.02f));
      m_bounce = std::clamp(Param(p, "elasticity", 0.6f), 0.f, 0.95f);
   }
   float Shade(const RenderContext& ctx, const EffectFrame& f, const PixelInfo& p, Color& out) const override
   {
      const float a = Pos(ctx, p);
      float v = 0.f;
      switch (m_mode)
      {
      case Mode::Sweep:
      {
         const float c = Cycle(f, m_period);
         const bool forward = c < 0.5f;
         const float head = forward ? 2.f * c : 2.f - 2.f * c;
         v = Head(a, head, forward ? 1.f : -1.f);
         break;
      }
      case Mode::Converge:
      case Mode::Diverge:
      {
         const float c = Cycle(f, m_period);
         const float d = m_mode == Mode::Converge ? 0.5f * c : 0.5f - 0.5f * c; // distance of the heads from the ends
         const float dirLow = m_mode == Mode::Converge ? 1.f : -1.f;
         v = std::max(Head(a, d, dirLow), Head(a, 1.f - d, -dirLow));
         break;
      }
      case Mode::Bounce:
      {
         // dropped from the far end (1), falls to 0 and bounces, each bounce `elasticity` times as fast;
         // endless instances drop again after coming to rest
         float t = f.t;
         float fall = m_period; // time of the first fall
         float total = fall;
         for (float k = m_bounce, b = 0; b < 12; b++, k *= m_bounce)
            total += 2.f * m_period * k;
         if (f.progress <= 0.f)
            t = std::fmod(t, total + 0.4f);
         float pos;
         if (t < fall)
            pos = 1.f - (t / fall) * (t / fall);
         else
         {
            t -= fall;
            pos = 0.f;
            float k = m_bounce;
            for (int b = 0; b < 12; b++, k *= m_bounce)
            {
               const float span = 2.f * m_period * k; // up and down
               if (t < span)
               {
                  const float s = t / span * 2.f - 1.f; // -1 .. 1
                  pos = k * k * (1.f - s * s);
                  break;
               }
               t -= span;
            }
         }
         const float d = a - pos;
         v = std::exp(-(d * d) / (m_head * m_head * 4.f));
         break;
      }
      }
      out = Lerp(f.color2.Max() > 0.f ? f.color2 : f.color, f.color, std::min(1.f, v * 1.5f));
      return v;
   }

private:
   // a head at `pos` moving in `dir`, with a tail behind it
   [[nodiscard]] float Head(float a, float pos, float dir) const
   {
      const float d = (pos - a) * dir; // > 0: behind the head
      const float core = std::exp(-(d * d) / (m_head * m_head));
      if (d <= 0.f || m_length <= 0.f)
         return core;
      const float tail = std::max(0.f, 1.f - d / m_length);
      return std::max(core, tail * tail);
   }
   enum class Mode { Sweep, Converge, Diverge, Bounce };
   Mode m_mode = Mode::Sweep;
   float m_period = 1.5f, m_length = 0.15f, m_head = 0.02f, m_bounce = 0.6f;
};

// Lightning. On a strip: a random stretch flickering with re-strikes. On a matrix: a leader steps down from the
// top, the sky flashes, a thick jagged bolt with branches strikes, goes dark and strikes again in the same
// channel, and the last strike leaves an afterglow.
class LightningEffect : public Effect
{
public:
   void Configure(const JsonValue& p, std::vector<std::string>& w) override
   {
      m_strikes = std::clamp(p["strikes"].AsInt(3), 1, 8);
      m_glowMs = std::max(10.f, Param(p, "glow_ms", 250.f));
      m_length = std::clamp(Param(p, "length", 0.6f), 0.05f, 1.f);
      m_flash = p.Has("flash") ? std::clamp(Param(p, "flash", 0.15f), 0.f, 1.f) : -1.f;
      m_bolts = std::clamp(p["bolts"].AsInt(1), 1, 4);
      m_branches = std::clamp(p["branches"].AsInt(2), 0, 4);
      const std::string mode = ToLower(p["mode"].AsString("arc"));
      m_arc = mode != "strike";
      if (m_arc && mode != "arc")
         w.push_back("lightning: mode must be arc or strike");
      m_flickerMs = std::max(10.f, Param(p, "flicker_ms", 50.f));
      m_growMs = std::max(0.f, Param(p, "grow_ms", 120.f));
      const std::string from = ToLower(p["from"].AsString("left"));
      m_from = from == "right" ? 1 : from == "center" ? 2 : 0;
      m_arcs = std::clamp(p["arcs"].AsInt(1), 1, 4);
      m_amplitude = std::clamp(Param(p, "amplitude", 0.4f), 0.f, 1.f);
      m_row = p.Has("row") ? std::clamp(Param(p, "row", 0.5f), 0.f, 1.f) : -1.f;
      m_core = std::clamp(Param(p, "core", 0.5f), 0.f, 1.f);
   }
   float Shade(const RenderContext& ctx, const EffectFrame& f, const PixelInfo& p, Color& out) const override
   {
      const Zone& z = ctx.layout->zones[p.zone];
      if (!z.IsMatrix())
         return ShadeStrip(z, f, p, out);
      return m_arc ? ShadeArc(z, f, p, out) : ShadeMatrix(z, f, p, out);
   }

private:
   float ShadeStrip(const Zone& z, const EffectFrame& f, const PixelInfo& p, Color& out) const
   {
      const float tMs = f.t * 1000.f;
      const float flashLevel = m_flash >= 0.f ? m_flash : 0.15f;
      float best = 0.f, flash = 0.f;
      for (int k = 0; k < m_strikes; k++)
      {
         const float start = k == 0 ? 0.f : static_cast<float>(k) * 70.f + Hash01(f.seed, k, 1u) * 90.f;
         if (tMs < start)
            break;
         const float age = tMs - start;
         const float bright = age < 40.f ? 1.f : std::exp(-(age - 40.f) / m_glowMs);
         if (bright < 0.01f)
            continue;
         flash = std::max(flash, bright * (k == 0 ? 1.f : 0.6f));
         // a segment of the strip; re-strikes reuse the first one's place, with a different shape
         const float a = Height(p);
         const float startPos = Hash01(f.seed, 91u, 0u) * (1.f - m_length);
         float v = 0.f;
         if (a >= startPos && a <= startPos + m_length)
         {
            const uint32_t led = static_cast<uint32_t>(a * static_cast<float>(Rows(z)));
            v = 0.35f + 0.65f * Hash01(f.seed + static_cast<uint32_t>(k) * 13u, led / 2u, 5u);
         }
         best = std::max(best, v * bright);
      }
      const float ambient = flashLevel * flash;
      if (best <= 0.f && ambient <= 0.f)
         return 0.f;
      out = Lerp(f.color, Color(1.f, 1.f, 1.f), std::clamp(best - 0.6f, 0.f, 0.4f) * 2.f);
      return std::max(best, ambient);
   }

   // Start time (ms) of strike k: the leader takes the first 60 ms, then strikes come with dark gaps between
   [[nodiscard]] float StrikeStart(const EffectFrame& f, int k) const
   {
      float t = kLeaderMs;
      for (int i = 1; i <= k; i++)
         t += 90.f + Hash01(f.seed, static_cast<uint32_t>(i), 41u) * 110.f;
      return t;
   }

   // Brightness of the channel at tMs: strikes flash for ~50 ms and drop fast; the last one glows out
   [[nodiscard]] float ChannelLevel(const EffectFrame& f, float tMs, int& strike) const
   {
      float level = 0.f;
      strike = -1;
      for (int k = 0; k < m_strikes; k++)
      {
         const float start = StrikeStart(f, k);
         if (tMs < start)
            break;
         const float age = tMs - start;
         const float on = 35.f + Hash01(f.seed, static_cast<uint32_t>(k), 43u) * 30.f;
         const float decay = k == m_strikes - 1 ? m_glowMs : 35.f;
         const float b = (age < on ? 1.f : std::exp(-(age - on) / decay)) * (k == 0 ? 1.f : 0.75f + 0.25f * Hash01(f.seed, static_cast<uint32_t>(k), 44u));
         if (b > level)
         {
            level = b;
            strike = k;
         }
      }
      return level;
   }

   // Column of bolt `b` at `row`, walking down from the top with jagged steps of up to 2 columns
   [[nodiscard]] int BoltColumn(const Zone& z, const EffectFrame& f, int b, int row) const
   {
      const float slot = (static_cast<float>(b) + 0.2f + 0.6f * Hash01(f.seed, static_cast<uint32_t>(b), 77u)) / static_cast<float>(m_bolts);
      int x = static_cast<int>(slot * static_cast<float>(z.width - 1) + 0.5f);
      for (int r = 1; r <= row; r++)
      {
         const float h = Hash01(f.seed + static_cast<uint32_t>(b) * 31u, static_cast<uint32_t>(r), 3u);
         x += h < 0.2f ? -2 : h < 0.5f ? -1 : h < 0.8f ? 1 : 2;
      }
      return std::clamp(x, 0, z.width - 1);
   }

   // How much of pixel (px, py) the bolt covers: 1 on the channel, less on its edges and branches
   [[nodiscard]] float BoltCover(const Zone& z, const EffectFrame& f, int b, int px, int py, bool withBranches) const
   {
      const int x = BoltColumn(z, f, b, py);
      const int prev = py > 0 ? BoltColumn(z, f, b, py - 1) : x;
      const int lo = std::min(x, prev), hi = std::max(x, prev);
      float v = 0.f;
      if (px >= lo && px <= hi)
         v = 1.f;
      else if (px == lo - 1 || px == hi + 1)
         v = 0.4f;
      if (!withBranches)
         return v;
      for (int br = 0; br < m_branches; br++)
      {
         const uint32_t bs = f.seed + static_cast<uint32_t>(b) * 101u + static_cast<uint32_t>(br) * 7u;
         const int fromRow = 1 + static_cast<int>(Hash01(bs, 1u, 50u) * static_cast<float>(std::max(1, z.height - 3)));
         const int len = 3 + static_cast<int>(Hash01(bs, 2u, 50u) * 3.f);
         if (py <= fromRow || py > fromRow + len)
            continue;
         const int dir = Hash01(bs, 3u, 50u) < 0.5f ? -1 : 1;
         const int steps = py - fromRow;
         const int bx = BoltColumn(z, f, b, fromRow) + dir * (steps + static_cast<int>(Hash01(bs, static_cast<uint32_t>(steps), 51u) * 1.99f));
         const int bxPrev = BoltColumn(z, f, b, fromRow) + dir * (steps - 1 + (steps > 1 ? static_cast<int>(Hash01(bs, static_cast<uint32_t>(steps - 1), 51u) * 1.99f) : 0));
         if (px >= std::min(bx, bxPrev) && px <= std::max(bx, bxPrev))
            v = std::max(v, 0.75f * (1.f - 0.12f * static_cast<float>(steps)));
      }
      return v;
   }

   // Arc: a jagged bolt across the matrix from side to side, in `color` with a white core. It shoots across,
   // then crackles: the path jumps to a new shape every `flicker_ms`, with forks and brightness flicker.
   [[nodiscard]] float ArcY(const Zone& z, const EffectFrame& f, uint32_t frame, int arc, int x) const
   {
      const float H = static_cast<float>(z.height - 1);
      const uint32_t s = f.seed * 7u + frame * 0x9E37u + static_cast<uint32_t>(arc) * 0x51EDu;
      const float center = m_row >= 0.f ? m_row * H : H * 0.5f;
      const float amp = m_amplitude * H;
      // control points every 3-5 columns joined by straight lines: sharp zigzag corners
      const int seg = 4;
      const int i = x / seg;
      const float k = static_cast<float>(x - i * seg) / static_cast<float>(seg);
      const auto point = [&](int n) {
         return center + (Hash01(s, static_cast<uint32_t>(n), 81u) * 2.f - 1.f) * amp;
      };
      float y = point(i) * (1.f - k) + point(i + 1) * k;
      // a little crackle per column
      y += (Hash01(s, static_cast<uint32_t>(x), 82u) - 0.5f) * 0.9f;
      return std::clamp(y, 0.f, H);
   }

   float ShadeArc(const Zone& z, const EffectFrame& f, const PixelInfo& p, Color& out) const
   {
      const float tMs = f.t * 1000.f;
      const int W = z.width;
      const int px = p.px;
      const float py = static_cast<float>(p.py);
      // shooting across first
      const float grow = m_growMs > 0.f ? std::min(1.f, tMs / m_growMs) : 1.f;
      bool reached;
      if (m_from == 1) reached = static_cast<float>(W - 1 - px) <= grow * static_cast<float>(W);
      else if (m_from == 2) reached = std::abs(static_cast<float>(px) - static_cast<float>(W - 1) * 0.5f) <= grow * static_cast<float>(W) * 0.5f;
      else reached = static_cast<float>(px) <= grow * static_cast<float>(W);
      if (!reached)
         return 0.f;
      const uint32_t frame = static_cast<uint32_t>(tMs / m_flickerMs);
      // brightness flicker, with short dropouts
      const float fl = Hash01(f.seed, frame, 90u);
      const float level = grow < 1.f ? 1.f : fl < 0.1f ? 0.15f : 0.7f + 0.3f * fl;
      float best = 0.f, core = 0.f;
      for (int a = 0; a < m_arcs; a++)
      {
         const float y = ArcY(z, f, frame, a, px);
         const float yl = px > 0 ? ArcY(z, f, frame, a, px - 1) : y;
         const float yr = px < W - 1 ? ArcY(z, f, frame, a, px + 1) : y;
         // the column covers the rows from its own y to halfway to its neighbors, so the line stays connected
         const float lo = std::min({ y, (y + yl) * 0.5f, (y + yr) * 0.5f });
         const float hi = std::max({ y, (y + yl) * 0.5f, (y + yr) * 0.5f });
         const float d = py < lo - 0.5f ? lo - 0.5f - py : py > hi + 0.5f ? py - hi - 0.5f : 0.f;
         float v = d <= 0.f ? 1.f : std::exp(-d * d / 0.35f) * 0.45f;
         if (d <= 0.f)
            core = std::max(core, 1.f);
         // forks: short diagonal offshoots
         for (int b = 0; b < m_branches; b++)
         {
            const uint32_t bs = f.seed + frame * 131u + static_cast<uint32_t>(a) * 17u + static_cast<uint32_t>(b) * 5u;
            const int cx = static_cast<int>(Hash01(bs, 1u, 83u) * static_cast<float>(W - 1));
            const int dirY = Hash01(bs, 2u, 83u) < 0.5f ? -1 : 1;
            const int dirX = Hash01(bs, 3u, 83u) < 0.5f ? -1 : 1;
            const int len = 2 + static_cast<int>(Hash01(bs, 4u, 83u) * 2.f);
            const int steps = (px - cx) * dirX;
            if (steps < 1 || steps > len)
               continue;
            const float by = ArcY(z, f, frame, a, cx) + static_cast<float>(dirY * steps);
            if (std::abs(py - by) < 0.6f)
               v = std::max(v, 0.6f * (1.f - 0.2f * static_cast<float>(steps)));
         }
         best = std::max(best, v);
      }
      if (best <= 0.f)
         return 0.f;
      out = core > 0.f ? Lerp(f.color, Color(1.f, 1.f, 1.f), m_core) : f.color;
      return best * level;
   }

   float ShadeMatrix(const Zone& z, const EffectFrame& f, const PixelInfo& p, Color& out) const
   {
      const float tMs = f.t * 1000.f;
      const Color white(1.f, 1.f, 1.f);
      const int px = p.px, py = p.py;
      if (tMs < kLeaderMs)
      {
         // the leader: a dim channel stepping down from the top
         const int reached = static_cast<int>(tMs / kLeaderMs * static_cast<float>(z.height));
         float v = 0.f;
         for (int b = 0; b < m_bolts; b++)
            if (py <= reached)
               v = std::max(v, BoltCover(z, f, b, px, py, false) * 0.3f);
         out = f.color;
         return v;
      }
      int strike = 0;
      const float level = ChannelLevel(f, tMs, strike);
      if (level < 0.005f)
         return 0.f;
      float bolt = 0.f;
      for (int b = 0; b < m_bolts; b++)
         bolt = std::max(bolt, BoltCover(z, f, b, px, py, strike == 0));
      // the sky lights up with each strike, brightest near the bolt
      const float flashLevel = m_flash >= 0.f ? m_flash : 0.45f;
      float near = 1e9f;
      for (int b = 0; b < m_bolts; b++)
         near = std::min(near, static_cast<float>(std::abs(px - BoltColumn(z, f, b, py))));
      const float sky = flashLevel * level * (0.35f + 0.65f * std::exp(-near / 10.f)) * (strike == m_strikes - 1 && tMs > StrikeStart(f, strike) + 80.f ? 0.4f : 1.f);
      const float b = bolt * level;
      if (b >= sky)
      {
         out = Lerp(f.color, white, 0.75f * bolt);
         return b;
      }
      out = f.color;
      return sky;
   }

   static constexpr float kLeaderMs = 60.f;
   int m_strikes = 3, m_bolts = 1, m_branches = 2;
   bool m_arc = true;
   int m_from = 0, m_arcs = 1;
   float m_flickerMs = 50.f, m_growMs = 120.f, m_amplitude = 0.4f, m_row = -1.f, m_core = 0.5f;
   float m_glowMs = 250.f, m_length = 0.6f, m_flash = -1.f;
};

// Text on a matrix, in a 5x7 pixel font: scrolling right to left, or still and centered
class TextEffect : public Effect
{
public:
   void Configure(const JsonValue& p, std::vector<std::string>& w) override
   {
      m_columns = RenderPixelText(p["text"].AsString(""), std::max(0, p["spacing"].AsInt(1)));
      if (m_columns.empty())
         w.push_back("text: no \"text\"");
      const std::string mode = ToLower(p["mode"].AsString("scroll"));
      m_scroll = mode != "center" && mode != "static";
      m_speed = std::max(1.f, Param(p, "speed", 24.f));
      m_gap = std::max(0, p["gap"].AsInt(8));
      m_row = p["row"].AsInt(-1);
      m_blinkHz = std::max(0.f, Param(p, "blink_hz", 0.f));
   }
   float Shade(const RenderContext& ctx, const EffectFrame& f, const PixelInfo& p, Color& out) const override
   {
      const Zone& z = ctx.layout->zones[p.zone];
      if (!z.IsMatrix() || m_columns.empty())
         return 0.f;
      if (m_blinkHz > 0.f && Fract(f.t * m_blinkHz) >= 0.5f)
         return 0.f;
      const int textW = static_cast<int>(m_columns.size());
      int offset; // zone column of the text's first column
      if (m_scroll)
      {
         // enters on the right, leaves on the left; endless instances repeat after a gap
         const float travelled = f.t * m_speed;
         const int span = z.width + textW + (f.progress > 0.f ? 0 : m_gap);
         const int shift = static_cast<int>(std::floor(travelled));
         offset = z.width - (f.progress > 0.f ? shift : shift % std::max(1, span));
      }
      else
         offset = (z.width - textW) / 2;
      const int col = static_cast<int>(p.px) - offset;
      const int top = m_row >= 0 ? m_row : std::max(0, (z.height - 7) / 2);
      const int row = static_cast<int>(p.py) - top;
      if (col < 0 || col >= textW || row < 0 || row >= 7)
         return 0.f;
      if (!(m_columns[static_cast<size_t>(col)] & (1u << row)))
         return 0.f;
      out = f.color2.Max() > 0.f ? Lerp(f.color, f.color2, static_cast<float>(row) / 6.f) : f.color;
      return 1.f;
   }

private:
   std::vector<uint8_t> m_columns;
   bool m_scroll = true;
   float m_speed = 24.f, m_blinkHz = 0.f;
   int m_gap = 8, m_row = -1;
};

// Rockets launched from the bottom that burst into falling sparks. On a matrix: a rocket with a trail rises,
// bursts with a flash that lights the sky around it, sparks fly out wide, slow down, fall and glitter out.
// On a strip: up the strip, sparks along it.
class FireworksEffect : public Effect
{
public:
   void Configure(const JsonValue& p, std::vector<std::string>& w) override
   {
      m_rockets = std::clamp(p["rockets"].AsInt(4), 1, 12);
      m_interval = std::max(0.05f, Param(p, "interval_ms", 400.f) / 1000.f);
      m_sparks = std::clamp(p["sparks"].AsInt(22), 3, 40);
      m_rise = std::max(0.05f, Param(p, "rise_ms", 450.f) / 1000.f);
      m_life = std::max(0.1f, Param(p, "burst_ms", 1400.f) / 1000.f);
      m_size = std::max(0.1f, Param(p, "size", 1.f));
      const std::string colors = ToLower(p["rocket_colors"].AsString("random"));
      m_effectColors = colors == "effect";
      if (!m_effectColors && colors != "random")
         w.push_back("fireworks: rocket_colors must be random or effect");
   }
   float Shade(const RenderContext& ctx, const EffectFrame& f, const PixelInfo& p, Color& out) const override
   {
      const Zone& z = ctx.layout->zones[p.zone];
      const float cycle = static_cast<float>(m_rockets) * m_interval + m_rise + m_life;
      const float t = f.progress > 0.f ? f.t : std::fmod(f.t, cycle);
      const uint32_t round = f.progress > 0.f ? 0u : static_cast<uint32_t>(f.t / cycle);
      return z.IsMatrix() ? ShadeMatrix(z, f, p, t, round, out) : ShadeStrip(z, f, p, t, round, out);
   }

private:
   [[nodiscard]] Color RocketColor(const EffectFrame& f, uint32_t rs, int i, uint32_t round) const
   {
      if (f.colors && f.palette && !f.colors->Empty())
      {
         const size_t n = f.colors->colors.size();
         return f.colors->colors[(static_cast<size_t>(round) * static_cast<size_t>(m_rockets) + static_cast<size_t>(i)) % n].Resolve(*f.palette, f.eventColor);
      }
      if (m_effectColors)
         return i % 2 && f.color2.Max() > 0.f ? f.color2 : f.color;
      return Color::FromHSV(Hash01(rs, 4u, 0u), 0.9f, 1.f);
   }

   float ShadeMatrix(const Zone& z, const EffectFrame& f, const PixelInfo& p, float t, uint32_t round, Color& out) const
   {
      const float H = static_cast<float>(z.height - 1);
      const float W = static_cast<float>(z.width - 1);
      const float px = static_cast<float>(p.px);
      const float py = Height(p) * H;
      // reach of a burst: wide, since the matrix is much wider than tall
      const float reachX = std::min(W * 0.5f, std::max(4.f, H * 1.6f)) * m_size;
      const float reachY = H * 0.55f * m_size;
      const float gravity = H * 0.45f; // rows / s^2
      const float drag = 4.f / m_life;
      const Color white(1.f, 1.f, 1.f);
      float best = 0.f;
      Color bestColor;
      const auto take = [&](float v, const Color& c) {
         if (v > best)
         {
            best = v;
            bestColor = c;
         }
      };
      for (int i = 0; i < m_rockets; i++)
      {
         const uint32_t rs = f.seed + round * 977u + static_cast<uint32_t>(i) * 131u;
         const float t0 = static_cast<float>(i) * m_interval + Hash01(rs, 1u, 0u) * m_interval * 0.4f;
         const float tau = t - t0;
         if (tau < 0.f)
            continue;
         // spread the rockets over the width: each one gets its own slot, in a shuffled order
         const int slot = static_cast<int>((static_cast<uint32_t>(i) * 7u + round * 3u) % static_cast<uint32_t>(m_rockets));
         const float x0 = (static_cast<float>(slot) + 0.25f + 0.5f * Hash01(rs, 2u, 0u)) / static_cast<float>(m_rockets) * W;
         const float apex = (0.55f + 0.3f * Hash01(rs, 3u, 0u)) * H;
         const Color c = RocketColor(f, rs, i, round);
         const bool twoTone = Hash01(rs, 9u, 0u) < 0.35f;
         const Color c2 = twoTone ? Color(1.f, 0.75f, 0.2f) : c;
         if (tau < m_rise)
         {
            // the rocket and its trail
            const float k = tau / m_rise;
            const float y = apex * k * (2.f - k);
            const float dx = px - x0;
            if (std::abs(dx) < 1.5f && py <= y + 1.f)
            {
               const float d = y - py; // below the head: trail
               const float v = d < -0.5f ? 0.f : d < 0.5f ? 1.f : std::max(0.f, 1.f - d / 3.f) * 0.5f;
               take(v * std::exp(-dx * dx / 0.3f), Color(1.f, 0.75f, 0.4f));
            }
            continue;
         }
         const float s = tau - m_rise;
         if (s > m_life)
            continue;
         // the flash at the burst point and the glow of the sky around it
         if (s < 0.25f)
         {
            const float dx = (px - x0) / reachX, dy = (py - apex) / std::max(1.f, reachY);
            const float r2 = dx * dx + dy * dy;
            const float flash = (1.f - s / 0.25f);
            take(flash * flash * std::exp(-r2 * 30.f), white);
            take(0.35f * flash * std::exp(-r2 * 1.5f), c);
         }
         const float fade = std::pow(1.f - s / m_life, 1.2f);
         const bool glitter = s > m_life * 0.55f;
         for (int j = 0; j < m_sparks; j++)
         {
            const float ang = 2.f * kPi * (static_cast<float>(j) + Hash01(rs, 10u + j, 2u) * 0.6f) / static_cast<float>(m_sparks);
            const float speed = 0.6f + 0.4f * Hash01(rs, 10u + j, 1u);
            const Color sc = (j % 2 && twoTone) ? c2 : c;
            // the spark now and a little earlier (its trail)
            for (int tr = 0; tr < 3; tr++)
            {
               const float st = s - static_cast<float>(tr) * 0.05f;
               if (st < 0.f)
                  break;
               const float out01 = (1.f - std::exp(-drag * st)); // slows down
               const float sx = x0 + std::cos(ang) * speed * reachX * out01;
               const float sy = apex + std::sin(ang) * speed * reachY * out01 - 0.5f * gravity * st * st;
               const float dx = px - sx, dy = py - sy;
               if (std::abs(dx) > 2.f || std::abs(dy) > 2.f)
                  continue;
               float v = std::exp(-(dx * dx + dy * dy) / 0.5f) * fade * (tr == 0 ? 1.f : tr == 1 ? 0.5f : 0.22f);
               if (glitter)
                  v *= Hash01(rs + static_cast<uint32_t>(j), static_cast<uint32_t>(f.t * 25.f), 61u) > 0.45f ? 1.f : 0.1f;
               take(v, s < 0.12f ? Lerp(white, sc, s / 0.12f) : sc);
            }
         }
      }
      out = bestColor;
      return best;
   }

   float ShadeStrip(const Zone& z, const EffectFrame& f, const PixelInfo& p, float t, uint32_t round, Color& out) const
   {
      const float H = static_cast<float>(Rows(z) - 1);
      const float py = Height(p) * H;
      const float radius = H * 0.12f * m_size;
      float best = 0.f;
      Color bestColor;
      for (int i = 0; i < m_rockets; i++)
      {
         const uint32_t rs = f.seed + round * 977u + static_cast<uint32_t>(i) * 131u;
         const float t0 = static_cast<float>(i) * m_interval + Hash01(rs, 1u, 0u) * m_interval * 0.4f;
         const float tau = t - t0;
         if (tau < 0.f)
            continue;
         const float apex = (0.4f + 0.45f * Hash01(rs, 3u, 0u)) * H;
         const Color c = RocketColor(f, rs, i, round);
         float v = 0.f;
         Color vc = c;
         if (tau < m_rise)
         {
            const float k = tau / m_rise;
            const float y = apex * k * (2.f - k);
            v = 0.8f * std::exp(-(py - y) * (py - y) / 0.5f);
            vc = Color(1.f, 0.8f, 0.5f);
         }
         else
         {
            const float s = tau - m_rise;
            if (s > m_life)
               continue;
            const float fade = std::pow(1.f - s / m_life, 1.5f);
            const float g = radius * 1.2f;
            for (int j = 0; j < m_sparks; j++)
            {
               const float speed = radius / 0.6f * (0.55f + 0.45f * Hash01(rs, 10u + j, 1u));
               const float sy = apex + (j % 2 ? 1.f : -1.f) * speed * s * (0.3f + 0.7f * Hash01(rs, 10u + j, 3u)) - 0.3f * g * s * s;
               v = std::max(v, std::exp(-(py - sy) * (py - sy) / 0.45f) * fade);
            }
            if (s < 0.06f)
               vc = Lerp(c, Color(1.f, 1.f, 1.f), 1.f - s / 0.06f);
         }
         if (v > best)
         {
            best = v;
            bestColor = vc;
         }
      }
      out = bestColor;
      return best;
   }

   int m_rockets = 4, m_sparks = 22;
   float m_interval = 0.4f, m_rise = 0.45f, m_life = 1.4f, m_size = 1.f;
   bool m_effectColors = false;
};

// Falling drops (or rising ones: "direction": "up"), each column on its own
class RainEffect : public Effect
{
public:
   void Configure(const JsonValue& p, std::vector<std::string>& w) override
   {
      m_density = std::max(0.05f, Param(p, "density", 1.5f));
      m_speed = std::max(0.05f, Param(p, "speed", 1.f));
      m_length = std::max(0.f, Param(p, "length", 0.3f));
      const std::string dir = ToLower(p["direction"].AsString("down"));
      m_up = dir == "up" || dir == "right";
      m_sideways = dir == "left" || dir == "right";
      if (dir != "up" && dir != "down" && !m_sideways)
         w.push_back("rain: direction must be down, up, left or right");
   }
   float Shade(const RenderContext& ctx, const EffectFrame& f, const PixelInfo& p, Color& out) const override
   {
      const Zone& z = ctx.layout->zones[p.zone];
      // sideways on a matrix: streaks along the rows (left / right); on a strip left / right = down / up
      const bool side = m_sideways && z.IsMatrix();
      const float H = static_cast<float>((side ? z.width : Rows(z)) - 1);
      const uint32_t column = static_cast<uint32_t>(p.zone) * 4096u + (side ? 2048u + p.py : z.IsMatrix() ? p.px : 0u);
      // a drop crosses the zone in 1/speed seconds (a strip: in LEDs / 8 per second, so long strips are not slow)
      const float crossS = (z.IsMatrix() ? 1.f : std::max(1.f, H / 24.f)) / m_speed;
      const float h = side ? static_cast<float>(p.px) : Height(p) * H; // LEDs from the bottom (sideways: from the left)
      const float phase = Hash01(f.seed, column, 7u);
      const float slots = f.t * m_density + phase;
      const int now = static_cast<int>(std::floor(slots));
      float best = 0.f;
      const int lookBack = static_cast<int>(std::ceil(crossS * (1.f + m_length) * m_density)) + 1;
      for (int s = now; s >= now - lookBack && s >= 0; s--)
      {
         if (Hash01(f.seed, column, static_cast<uint32_t>(s) * 3u + 1u) > 0.7f)
            continue; // not every slot has a drop
         const float born = (static_cast<float>(s) - phase + Hash01(f.seed, column, static_cast<uint32_t>(s) * 3u + 2u) * 0.8f) / m_density;
         const float age = f.t - born;
         if (age < 0.f)
            continue;
         const float speed = (H + 1.f) / crossS * (0.75f + 0.5f * Hash01(f.seed, column, static_cast<uint32_t>(s) * 3u + 3u));
         const float head = m_up ? age * speed : H - age * speed;
         const float behind = m_up ? head - h : h - head; // > 0: in the tail
         const float tail = m_length * (H + 1.f);
         float v = 0.f;
         if (std::abs(behind) < 0.5f)
            v = 1.f;
         else if (behind > 0.f && behind < tail)
            v = (1.f - behind / tail) * (1.f - behind / tail) * 0.8f;
         best = std::max(best, v);
      }
      out = f.color2.Max() > 0.f ? Lerp(f.color2, f.color, best) : f.color;
      return best;
   }

private:
   float m_density = 1.5f, m_speed = 1.f, m_length = 0.3f;
   bool m_up = false, m_sideways = false;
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
      { "fire", [] { return std::make_unique<FireEffect>(); } },
      { "meter", [] { return std::make_unique<MeterEffect>(); } },
      { "scanner", [] { return std::make_unique<ScannerEffect>(); } },
      { "lightning", [] { return std::make_unique<LightningEffect>(); } },
      { "text", [] { return std::make_unique<TextEffect>(); } },
      { "fireworks", [] { return std::make_unique<FireworksEffect>(); } },
      { "rain", [] { return std::make_unique<RainEffect>(); } },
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
