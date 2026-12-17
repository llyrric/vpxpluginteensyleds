// SPDX-License-Identifier: GPL-3.0-or-later
// DOF effect runtime. The behaviour of every effect follows DirectOutput / libdof (fx/timmedfx, fx/valuefx,
// fx/matrixfx, ledcontrol/setup/Configurator), re-expressed on an alarm scheduler driven by the engine clock.
#include "teensyfx/DofEngine.h"
#include "teensyfx/Util.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <set>

namespace teensyfx::dof {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kStepMs = 30.0;       // DOF refresh interval of shift / plasma / flicker effects
constexpr double kFadeStepMs = 15.0;   // DOF uses 30 ms fade steps; finer steps give smoother fades, same timing

int Limit(int v, int lo, int hi) { return std::clamp(v, lo, hi); }

// RGBAMatrix*Effect.GetEffectValue: inactive + (active - inactive) * v / 255, per channel, integer math
Rgba8 EffectValue(Rgba8 active, Rgba8 inactive, int v)
{
   v = Limit(v, 0, 255);
   auto ch = [v](int a, int i) { return static_cast<uint8_t>(i + Limit(static_cast<int>(static_cast<float>(a - i) * v / 255), 0, 255)); };
   return { ch(active.r, inactive.r), ch(active.g, inactive.g), ch(active.b, inactive.b), ch(active.a, inactive.a) };
}

Rgba8 Transparent(Rgba8 c)
{
   c.a = 0;
   return c;
}

struct Area
{
   int left = 0, top = 0, right = 0, bottom = 0;
   [[nodiscard]] int W() const { return right - left + 1; }
   [[nodiscard]] int H() const { return bottom - top + 1; }
};

// MatrixEffectBase.Init
Area ComputeArea(const Toy& toy, float left, float top, float width, float height)
{
   const int w = toy.Width(), h = toy.Height();
   Area a;
   a.left = Limit(static_cast<int>(std::floor(w / 100.f * left)), 0, w - 1);
   a.top = Limit(static_cast<int>(std::floor(h / 100.f * top)), 0, h - 1);
   a.right = Limit(static_cast<int>(std::floor(w / 100.f * std::clamp(left + width, 0.f, 100.f))), 0, w - 1);
   a.bottom = Limit(static_cast<int>(std::floor(h / 100.f * std::clamp(top + height, 0.f, 100.f))), 0, h - 1);
   if (a.left > a.right)
      std::swap(a.left, a.right);
   if (a.top > a.bottom)
      std::swap(a.top, a.bottom);
   return a;
}

using PixelGrid = std::vector<std::vector<Rgba8>>; // [x][y]

// ------------------------------------------------------------------------------------------------
// Effect chain wrappers

class FullRangeNode : public Node
{
public:
   void Trigger(ElementData d) override
   {
      d.value = d.value == 0 ? 0 : 255;
      const uint64_t key = ElementKey(d.type, d.number);
      auto it = m_prev.find(key);
      if (it == m_prev.end() || it->second != d.value)
      {
         m_prev[key] = d.value;
         Fire(d);
      }
   }

private:
   std::unordered_map<uint64_t, int> m_prev;
};

class InvertNode : public Node
{
public:
   void Trigger(ElementData d) override
   {
      d.value = 255 - d.value;
      Fire(d);
   }
};

class DelayNode : public Node
{
public:
   explicit DelayNode(int ms) : m_ms(ms) { }
   void Trigger(ElementData d) override
   {
      if (m_ms > 0)
         rt->Sched().At(rt->Sched().Now() + m_ms, [this, d] { Fire(d); });
      else
         Fire(d);
   }

private:
   int m_ms;
};

class ExtendNode : public Node
{
public:
   explicit ExtendNode(int ms) : m_ms(ms) { }
   void Trigger(ElementData d) override
   {
      if (d.value != 0 || m_ms <= 0)
         Fire(d);
      else
         rt->Sched().At(rt->Sched().Now() + m_ms, [this, d] { Fire(d); });
   }

private:
   int m_ms;
};

class MinDurationNode : public Node
{
public:
   explicit MinDurationNode(int ms) : m_ms(ms) { }
   void Trigger(ElementData d) override
   {
      const double now = rt->Sched().Now();
      if (d.value != 0)
      {
         // RetriggerBehaviour.Restart
         m_start = now;
         m_untrigger = d;
         Fire(d);
         m_active = true;
      }
      else if (m_active && m_untrigger.type == d.type && m_untrigger.number == d.number)
      {
         const double elapsed = now - m_start;
         if (elapsed >= m_ms)
            End();
         else
         {
            const uint64_t gen = ++m_gen;
            rt->Sched().At(now + (m_ms - elapsed), [this, gen] { if (gen == m_gen) End(); });
         }
      }
   }

private:
   void End()
   {
      if (m_active)
      {
         ElementData d = m_untrigger;
         d.value = 0;
         Fire(d);
      }
      m_active = false;
   }
   int m_ms;
   bool m_active = false;
   double m_start = 0;
   ElementData m_untrigger;
   uint64_t m_gen = 0;
};

class MaxDurationNode : public Node
{
public:
   explicit MaxDurationNode(int ms) : m_ms(std::max(1, ms)) { }
   void Trigger(ElementData d) override
   {
      if (d.value != 0)
      {
         Fire(d);
         m_untrigger = d;
         m_untrigger.value = 0;
         const uint64_t gen = ++m_gen;
         rt->Sched().At(rt->Sched().Now() + m_ms, [this, gen] {
            if (gen != m_gen)
               return;
            Fire(m_untrigger);
            m_active = false;
         });
         m_active = true;
      }
      else if (m_active && m_untrigger.type == d.type && m_untrigger.number == d.number)
      {
         Fire(d);
         ++m_gen;
         m_active = false;
      }
   }

private:
   int m_ms;
   bool m_active = false;
   ElementData m_untrigger;
   uint64_t m_gen = 0;
};

class DurationNode : public Node
{
public:
   explicit DurationNode(int ms) : m_ms(ms) { }
   void Trigger(ElementData d) override
   {
      if (d.value == 0)
         return;
      if (!m_active)
      {
         Fire(d);
         m_active = true;
      }
      // (re)start the end alarm (RetriggerBehaviour.Restart)
      const uint64_t gen = ++m_gen;
      d.value = 0;
      rt->Sched().At(rt->Sched().Now() + m_ms, [this, gen, d] {
         if (gen != m_gen)
            return;
         Fire(d);
         m_active = false;
      });
   }

private:
   int m_ms;
   bool m_active = false;
   uint64_t m_gen = 0;
};

class BlinkNode : public Node
{
public:
   BlinkNode(int activeMs, int inactiveMs, int low) : m_activeMs(std::max(1, activeMs)), m_inactiveMs(std::max(1, inactiveMs)), m_low(Limit(low, 0, 255)) { }
   void Trigger(ElementData d) override
   {
      if (d.value != 0)
      {
         m_data = d;
         m_org = d.value;
         if (!m_enabled)
         {
            m_enabled = true;
            m_state = false;
            DoBlink();
         }
         else if (m_state)
         {
            m_data.value = m_org;
            Fire(m_data);
         }
      }
      else if (m_enabled)
      {
         m_enabled = false;
         ++m_gen;
         m_data.value = 0;
         Fire(m_data);
      }
   }

private:
   void DoBlink()
   {
      m_state = !m_state;
      if (m_state)
      {
         m_data.value = m_org;
         Schedule(m_activeMs);
      }
      else if (m_enabled)
      {
         m_data.value = m_low;
         Schedule(m_inactiveMs);
      }
      else
         m_data.value = 0;
      Fire(m_data);
   }
   void Schedule(int ms)
   {
      const uint64_t gen = ++m_gen;
      rt->Sched().At(rt->Sched().Now() + ms, [this, gen] { if (gen == m_gen) DoBlink(); });
   }
   int m_activeMs, m_inactiveMs, m_low;
   bool m_enabled = false, m_state = false;
   int m_org = 0;
   ElementData m_data;
   uint64_t m_gen = 0;
};

class FadeNode : public Node
{
public:
   FadeNode(int upMs, int downMs) : m_up(upMs), m_down(downMs) { }
   void Trigger(ElementData d) override
   {
      if (d.value == m_target)
         return;
      m_target = Limit(d.value, 0, 255);
      m_data = d;
      const double duration = m_current < m_target ? m_up : m_down;
      const int steps = duration > 0 ? static_cast<int>(duration / kFadeStepMs) : 0;
      if (steps > 0)
      {
         m_step = static_cast<float>(m_target - m_current) / steps;
         m_lastSent = -1;
         Step();
      }
      else
      {
         ++m_gen;
         m_current = static_cast<float>(m_target);
         m_lastSent = -1;
         Fire(m_data);
      }
   }

private:
   void Step()
   {
      m_current += m_step;
      if ((m_current < m_target && m_step > 0) || (m_current > m_target && m_step < 0))
      {
         const uint64_t gen = ++m_gen;
         rt->Sched().At(rt->Sched().Now() + kFadeStepMs, [this, gen] { if (gen == m_gen) Step(); });
      }
      else
      {
         ++m_gen;
         m_current = static_cast<float>(m_target);
      }
      if (m_lastSent != static_cast<int>(m_current))
      {
         m_lastSent = static_cast<int>(m_current);
         m_data.value = m_lastSent;
         Fire(m_data);
      }
   }
   int m_up, m_down;
   int m_target = -1;
   float m_current = 0.f, m_step = 0.f;
   int m_lastSent = -1;
   ElementData m_data;
   uint64_t m_gen = 0;
};

class ConditionNode : public Node
{
public:
   explicit ConditionNode(Condition c) : m_cond(std::move(c)) { }
   void Trigger(ElementData d) override
   {
      const double v = m_cond.Evaluate([this](char t, int n) { return static_cast<double>(rt->ElementValue(t, n)); });
      d.value = v != 0.0 ? 255 : 0;
      Fire(d);
   }
   [[nodiscard]] const Condition& Cond() const { return m_cond; }

private:
   Condition m_cond;
};

// ------------------------------------------------------------------------------------------------
// Matrix effects (leaves)

class MatrixLeaf : public Node
{
public:
   MatrixLeaf(Toy* toy, int layer, Area area) : m_toy(toy), m_layer(layer), m_area(area) { }

protected:
   void Fill(Rgba8 c)
   {
      for (int x = m_area.left; x <= m_area.right; x++)
         for (int y = m_area.top; y <= m_area.bottom; y++)
            m_toy->Set(m_layer, x, y, c);
   }
   Toy* m_toy;
   int m_layer;
   Area m_area;
};

class ColorLeaf : public MatrixLeaf
{
public:
   ColorLeaf(Toy* toy, int layer, Area area, Rgba8 color, bool onOff) : MatrixLeaf(toy, layer, area), m_active(color), m_inactive(Transparent(color)), m_onOff(onOff) { }
   void Trigger(ElementData d) override
   {
      int v = Limit(d.value, 0, 255);
      if (v > 0 && m_onOff)
         v = 255;
      Fill(EffectValue(m_active, m_inactive, v));
   }

private:
   Rgba8 m_active, m_inactive;
   bool m_onOff;
};

class ShiftLeaf : public MatrixLeaf
{
public:
   ShiftLeaf(Toy* toy, int layer, Area area, Rgba8 color, char dir, int speed, int accel)
      : MatrixLeaf(toy, layer, area), m_active(color), m_inactive(Transparent(color)), m_dir(dir)
   {
      // MatrixShiftEffectBase.BuildStep2ElementTable (1000 / 30 is an integer division in DOF)
      const float n = static_cast<float>(Elements());
      float pos = 0.f;
      float sp = n / 100.f * (static_cast<float>(speed) / 33.f);
      const float ac = n / 100.f * (static_cast<float>(accel) / 33.f);
      while (pos <= n && m_table.size() < 20000)
      {
         m_table.push_back(std::clamp(pos, 0.f, n));
         pos += sp;
         sp = std::clamp(sp + ac, 0.f, 10000.f);
      }
      m_table.push_back(std::clamp(pos, 0.f, n));
   }

   void Trigger(ElementData d) override
   {
      if (d.value == m_lastTrigger)
         return;
      m_lastTrigger = d.value;
      const double now = rt->Sched().Now();
      if (m_isActive)
         Advance(now);
      if (!m_isActive)
      {
         m_isActive = true;
         m_step = 0;
         m_t0 = now;
      }
      m_buffer[m_step] = { d.value, now };
      Render(now);
   }

   void Tick(double now) override
   {
      if (!m_isActive)
         return;
      Advance(now);
      if (m_isActive)
         Render(now);
   }

private:
   struct Entry { int value; double start; };
   [[nodiscard]] int Elements() const { return (m_dir == 'L' || m_dir == 'R') ? m_area.W() : m_area.H(); }

   // Runs DOF's per step bookkeeping for the steps that elapsed
   void Advance(double now)
   {
      const int target = static_cast<int>(std::floor((now - m_t0) / kStepMs));
      while (m_isActive && m_step < target)
      {
         const int dropKey = m_step - (static_cast<int>(m_table.size()) - 1);
         auto it = m_buffer.find(dropKey);
         if (it != m_buffer.end())
         {
            m_lastDiscarded = it->second.value;
            m_buffer.erase(it);
         }
         if (!m_buffer.empty() || m_lastDiscarded != 0)
            m_step++;
         else
         {
            // finished: everything has scrolled out
            Write(std::vector<float>(static_cast<size_t>(Elements()), 0.f));
            m_lastDiscarded = 0;
            m_step = 0;
            m_isActive = false;
         }
      }
   }

   [[nodiscard]] float Position(double ageSteps) const
   {
      if (ageSteps <= 0)
         return m_table.front();
      const double last = static_cast<double>(m_table.size() - 1);
      if (ageSteps >= last)
         return m_table.back();
      const size_t i = static_cast<size_t>(ageSteps);
      const float f = static_cast<float>(ageSteps - static_cast<double>(i));
      return m_table[i] + (m_table[i + 1] - m_table[i]) * f;
   }

   void Render(double now)
   {
      const int n = Elements();
      std::vector<float> values(static_cast<size_t>(n), 0.f);
      auto segment = [&](float a, float b, int v) {
         if (b <= a || v == 0)
            return;
         for (int i = std::max(0, static_cast<int>(std::floor(a))); i < std::min(n, static_cast<int>(std::ceil(b))); i++)
         {
            const float overlap = std::min(b, static_cast<float>(i + 1)) - std::max(a, static_cast<float>(i));
            if (overlap > 0)
               values[static_cast<size_t>(i)] += overlap * static_cast<float>(v);
         }
      };
      float from = static_cast<float>(n);
      int last = m_lastDiscarded;
      for (const auto& [key, e] : m_buffer) // oldest first
      {
         const float to = std::min(from, Position((now - e.start) / kStepMs));
         segment(to, from, last);
         from = to;
         last = e.value;
      }
      segment(0.f, from, last);
      Write(values);
   }

   void Write(const std::vector<float>& values)
   {
      const int n = Elements();
      for (int i = 0; i < n; i++)
      {
         const Rgba8 c = EffectValue(m_active, m_inactive, Limit(static_cast<int>(values[static_cast<size_t>(i)]), 0, 255));
         switch (m_dir)
         {
         case 'R':
            for (int y = m_area.top; y <= m_area.bottom; y++) m_toy->Set(m_layer, m_area.left + i, y, c);
            break;
         case 'D':
            for (int x = m_area.left; x <= m_area.right; x++) m_toy->Set(m_layer, x, m_area.top + i, c);
            break;
         case 'U':
            for (int x = m_area.left; x <= m_area.right; x++) m_toy->Set(m_layer, x, m_area.bottom - i, c);
            break;
         case 'L':
         default:
            for (int y = m_area.top; y <= m_area.bottom; y++) m_toy->Set(m_layer, m_area.right - i, y, c);
            break;
         }
      }
   }

   Rgba8 m_active, m_inactive;
   char m_dir;
   std::vector<float> m_table;
   std::map<int, Entry> m_buffer;
   int m_lastTrigger = 0, m_lastDiscarded = 0, m_step = 0;
   bool m_isActive = false;
   double m_t0 = 0;
};

class FlickerLeaf : public MatrixLeaf
{
public:
   FlickerLeaf(Toy* toy, int layer, Area area, Rgba8 color, int density, int minMs, int maxMs, int fadeMs)
      : MatrixLeaf(toy, layer, area), m_active(color), m_inactive(Transparent(color)), m_density(Limit(density, 1, 99)),
        m_min(minMs > 0 ? minMs : 60), m_max(maxMs > 0 ? maxMs : 150), m_fadeUp(fadeMs), m_fadeDown(fadeMs)
   {
      for (int y = m_area.top; y <= m_area.bottom; y++)
         for (int x = m_area.left; x <= m_area.right; x++)
            m_inactiveObjs.push_back({ x, y, 0, 0.0 });
   }
   void Trigger(ElementData d) override
   {
      m_value = d.value;
      if (m_value > 0 && !m_isActive)
      {
         m_next = rt->Sched().Now();
         Tick(m_next);
      }
   }
   void Tick(double now) override
   {
      if (!m_isActive && m_value <= 0)
         return;
      while (now >= m_next)
      {
         DoFlicker(m_next);
         m_next += kStepMs;
         if (!m_isActive)
            break;
      }
   }

private:
   struct Obj { int x, y; int durationMs; double start; };
   void DoFlicker(double now)
   {
      const int v = Limit(m_value, 0, 255);
      if (v > 0)
      {
         m_isActive = true;
         const int leds = m_area.W() * m_area.H();
         const int flickerLeds = Limit(static_cast<int>(leds / 100.0 * m_density), 1, leds);
         int lo = m_min, hi = m_max;
         if (hi < lo)
            std::swap(lo, hi);
         while (static_cast<int>(m_activeObjs.size()) < flickerLeds && !m_inactiveObjs.empty())
         {
            std::uniform_int_distribution<int> pick(0, static_cast<int>(m_inactiveObjs.size()) - 1);
            const int idx = pick(rt->Rng());
            Obj o = m_inactiveObjs[static_cast<size_t>(idx)];
            m_inactiveObjs.erase(m_inactiveObjs.begin() + idx);
            o.start = now;
            std::uniform_int_distribution<int> dur(lo, std::max(lo, hi - 1));
            o.durationMs = dur(rt->Rng()) + m_fadeDown;
            m_activeObjs.push_back(o);
         }
         std::uniform_real_distribution<double> coin(0.0, 1.0);
         for (int i = static_cast<int>(m_activeObjs.size()) - 1; i >= 0; i--)
         {
            Obj& o = m_activeObjs[static_cast<size_t>(i)];
            const int age = static_cast<int>(now - o.start);
            int fv;
            if (age > o.durationMs + m_fadeDown)
            {
               if (age > (o.durationMs + m_fadeDown) * 2 || coin(rt->Rng()) > 0.5)
               {
                  m_toy->Set(m_layer, o.x, o.y, EffectValue(m_active, m_inactive, 0));
                  m_inactiveObjs.push_back(o);
                  m_activeObjs.erase(m_activeObjs.begin() + i);
                  continue;
               }
               fv = 0;
            }
            else if (m_fadeUp > 0 && age < m_fadeUp && age < o.durationMs)
               fv = static_cast<int>(static_cast<double>(v) / m_fadeUp * age);
            else if (age > o.durationMs && m_fadeDown > 0)
            {
               fv = o.durationMs < m_fadeUp ? static_cast<int>(static_cast<double>(v) / m_fadeUp * o.durationMs) : v;
               fv = fv - static_cast<int>(static_cast<double>(fv) / m_fadeDown * (age - o.durationMs));
            }
            else
               fv = v;
            m_toy->Set(m_layer, o.x, o.y, EffectValue(m_active, m_inactive, Limit(fv, 0, 255)));
         }
      }
      else
      {
         for (const Obj& o : m_activeObjs)
            m_toy->Set(m_layer, o.x, o.y, EffectValue(m_active, m_inactive, 0));
         m_inactiveObjs.insert(m_inactiveObjs.end(), m_activeObjs.begin(), m_activeObjs.end());
         m_activeObjs.clear();
         m_isActive = false;
      }
   }
   Rgba8 m_active, m_inactive;
   int m_density, m_min, m_max, m_fadeUp, m_fadeDown;
   int m_value = 0;
   bool m_isActive = false;
   double m_next = 0;
   std::vector<Obj> m_activeObjs, m_inactiveObjs;
};

class PlasmaLeaf : public MatrixLeaf
{
public:
   PlasmaLeaf(Toy* toy, int layer, Area area, Rgba8 c1, Rgba8 c2, Rgba8 inactive, int speed, int density)
      : MatrixLeaf(toy, layer, area), m_c1(c1), m_c2(c2), m_inactive(inactive), m_speed(speed), m_density(density) { }
   void Trigger(ElementData d) override
   {
      m_value = d.value;
      if (m_value > 0 && !m_isActive)
      {
         m_isActive = true;
         m_last = rt->Sched().Now();
         m_time += m_speed / 2000.0;
         Draw();
      }
   }
   void Tick(double now) override
   {
      if (!m_isActive)
         return;
      if (m_value > 0)
      {
         m_time += (now - m_last) / kStepMs * (m_speed / 2000.0);
         m_last = now;
         Draw();
      }
      else
      {
         m_isActive = false;
         for (int y = m_area.top; y <= m_area.bottom; y++)
            for (int x = m_area.left; x <= m_area.right; x++)
               m_toy->Set(m_layer, x, y, Value(0, 0, 0));
      }
   }

private:
   // RGBAMatrixPlasmaEffect.GetEffectValue
   [[nodiscard]] Rgba8 Value(int trigger, double time, double value) const
   {
      const double blend = (std::sin(value * kPi * 2 + time) + 1) / 2;
      Rgba8 b;
      b.r = static_cast<uint8_t>(blend * m_c1.r + (1 - blend) * m_c2.r);
      b.g = static_cast<uint8_t>(blend * m_c1.g + (1 - blend) * m_c2.g);
      b.b = static_cast<uint8_t>(blend * m_c1.b + (1 - blend) * m_c2.b);
      b.a = static_cast<uint8_t>((blend * m_c1.a + (1 - blend) * m_c2.a) * value);
      return EffectValue(b, m_inactive, trigger);
   }
   // MatrixPlasmaEffectBase.DrawFrame (density divisions are integer divisions in DOF)
   void Draw()
   {
      const int f = Limit(m_value, 0, 255);
      const int w = m_area.W(), h = m_area.H();
      const double s = 1.0 / std::max(w, h); // scale 100 %
      const double d28 = kPi * (m_density / 28), d56 = kPi * (m_density / 56);
      const double cosT = std::cos(m_time), sinA = 0.5 * std::sin(m_time / 1.1767), cosB = 0.5 * std::cos(m_time / 1.833371);
      for (int x = 0; x < w; x++)
      {
         const double xx = s * x;
         const double xw1 = std::sin(xx * d28 + m_time);
         const double xw2 = xx * std::sin(m_time / 2.567);
         for (int y = 0; y < h; y++)
         {
            const double yy = s * y;
            double v = xw1 + std::sin(d28 * (xw2 + yy * cosT) + m_time);
            const double cx = xx + sinA, cy = yy + cosB;
            v += std::sin(std::sqrt(d56 * d56 * (cx * cx + cy * cy) + 1) + m_time);
            v = std::clamp((v + 3) / 6.0, 0.0, 1.0);
            m_toy->Set(m_layer, m_area.left + x, m_area.top + y, Value(f, m_time, v));
         }
      }
   }
   Rgba8 m_c1, m_c2, m_inactive;
   int m_speed, m_density;
   int m_value = 0;
   bool m_isActive = false;
   double m_time = 0, m_last = 0;
};

// Applies RGBAMatrixColorScaleBitmapEffect's color scaling: pixel brightness -> inactive..active color
void ColorScale(PixelGrid& px, Rgba8 active)
{
   const Rgba8 inactive = Transparent(active);
   for (auto& col : px)
      for (Rgba8& p : col)
      {
         const int br = Limit(static_cast<int>((p.r + p.g + p.b) / 3.0), 0, 255);
         auto ch = [br](int a, int i) { return static_cast<uint8_t>(Limit(static_cast<int>(i + static_cast<float>(a - i) * br / 255.f), 0, 255)); };
         p = { ch(active.r, inactive.r), ch(active.g, inactive.g), ch(active.b, inactive.b), ch(active.a, inactive.a) };
      }
}

class BitmapLeaf : public MatrixLeaf
{
public:
   BitmapLeaf(Toy* toy, int layer, Area area, PixelGrid px) : MatrixLeaf(toy, layer, area), m_px(std::move(px)) { }
   void Trigger(ElementData d) override
   {
      const int v = Limit(d.value, 0, 255);
      for (int y = 0; y < m_area.H(); y++)
         for (int x = 0; x < m_area.W(); x++)
         {
            Rgba8 p = m_px[static_cast<size_t>(x)][static_cast<size_t>(y)];
            p.a = static_cast<uint8_t>(static_cast<float>(p.a) * v / 255);
            m_toy->Set(m_layer, m_area.left + x, m_area.top + y, p);
         }
   }

private:
   PixelGrid m_px;
};

class AnimationLeaf : public MatrixLeaf
{
public:
   AnimationLeaf(Toy* toy, int layer, Area area, std::vector<PixelGrid> frames, int frameMs, char behaviour)
      : MatrixLeaf(toy, layer, area), m_frames(std::move(frames)), m_frameMs(std::max(1, frameMs)), m_behaviour(behaviour) { }
   void Trigger(ElementData d) override
   {
      if (d.value > 0)
      {
         m_fade = d.value;
         if (!m_isActive)
         {
            m_isActive = true;
            if (m_behaviour != 'C')
               m_step = 0;
            m_next = rt->Sched().Now() + m_frameMs;
            Animate();
         }
      }
      else
         Stop();
   }
   void Tick(double now) override
   {
      while (m_isActive && now >= m_next)
      {
         m_next += m_frameMs;
         Animate();
      }
   }

private:
   void Stop()
   {
      if (!m_isActive)
         return;
      m_isActive = false;
      Fill(Rgba8 {});
   }
   void Animate()
   {
      if (m_step < static_cast<int>(m_frames.size()))
      {
         const PixelGrid& px = m_frames[static_cast<size_t>(m_step)];
         for (int y = 0; y < m_area.H(); y++)
            for (int x = 0; x < m_area.W(); x++)
            {
               Rgba8 p = px[static_cast<size_t>(x)][static_cast<size_t>(y)];
               p.a = static_cast<uint8_t>(static_cast<float>(p.a) * m_fade / 255);
               m_toy->Set(m_layer, m_area.left + x, m_area.top + y, p);
            }
         m_step++;
         if (m_behaviour != 'O')
            m_step %= static_cast<int>(m_frames.size());
      }
      else
      {
         m_step = 0;
         if (m_behaviour == 'O')
            Stop();
      }
   }
   std::vector<PixelGrid> m_frames;
   int m_frameMs;
   char m_behaviour;
   int m_fade = 0, m_step = 0;
   bool m_isActive = false;
   double m_next = 0;
};

std::vector<PixelGrid> AnimationFrames(const Image& img, const Area& a, int frame, int left, int top, int width, int height, char direction, int count, int stepSize)
{
   std::vector<PixelGrid> frames;
   stepSize = std::max(1, stepSize);
   switch (direction)
   {
   case 'F':
   {
      int steps = count;
      if (frame + steps * stepSize > static_cast<int>(img.frames.size()))
         steps = (static_cast<int>(img.frames.size()) - frame) / stepSize;
      for (int s = 0; s < steps; s++)
         frames.push_back(img.Clip(frame + s, a.W(), a.H(), left, top, width, height));
      break;
   }
   case 'R':
      for (int s = 0; s < count; s++)
         frames.push_back(img.Clip(frame, a.W(), a.H(), left + s * stepSize, top, width, height));
      break;
   case 'D':
      for (int s = 0; s < count; s++)
         frames.push_back(img.Clip(frame, a.W(), a.H(), left, top + s * stepSize, width, height));
      break;
   default:
      frames.push_back(img.Clip(frame, a.W(), a.H(), left, top, width, height));
      break;
   }
   return frames;
}

} // namespace

// ------------------------------------------------------------------------------------------------
// Scheduler

void Scheduler::At(double timeMs, Fn fn)
{
   m_heap.push_back({ timeMs, m_seq++, std::move(fn) });
   std::push_heap(m_heap.begin(), m_heap.end(), Later {});
}

void Scheduler::RunUntil(double timeMs)
{
   while (!m_heap.empty() && m_heap.front().time <= timeMs)
   {
      std::pop_heap(m_heap.begin(), m_heap.end(), Later {});
      Alarm a = std::move(m_heap.back());
      m_heap.pop_back();
      m_now = std::max(m_now, a.time);
      a.fn();
   }
   m_now = std::max(m_now, timeMs);
}

void Scheduler::Clear()
{
   m_heap.clear();
}

// ------------------------------------------------------------------------------------------------
// Toy

std::vector<Rgba8>& Toy::Layer(int nr)
{
   auto it = m_layers.find(nr);
   if (it == m_layers.end())
      it = m_layers.emplace(nr, std::vector<Rgba8>(static_cast<size_t>(m_width) * static_cast<size_t>(m_height))).first;
   return it->second;
}

void Toy::Set(int layer, int x, int y, Rgba8 c)
{
   if (x < 0 || y < 0 || x >= m_width || y >= m_height)
      return;
   Layer(layer)[static_cast<size_t>(y) * static_cast<size_t>(m_width) + static_cast<size_t>(x)] = c;
}

void Toy::Composite(std::vector<float>& rgb) const
{
   const size_t n = static_cast<size_t>(m_width) * static_cast<size_t>(m_height);
   rgb.assign(n * 3, 0.f);
   for (const auto& [nr, layer] : m_layers) // ascending layer numbers
   {
      for (size_t i = 0; i < n; i++)
      {
         const Rgba8 c = layer[i];
         if (c.a == 0)
            continue;
         const float a = c.a / 255.f;
         rgb[i * 3 + 0] = rgb[i * 3 + 0] * (1.f - a) + c.r * a;
         rgb[i * 3 + 1] = rgb[i * 3 + 1] * (1.f - a) + c.g * a;
         rgb[i * 3 + 2] = rgb[i * 3 + 2] * (1.f - a) + c.b * a;
      }
   }
}

// ------------------------------------------------------------------------------------------------
// Runtime

Node* Runtime::Own(std::unique_ptr<Node> n)
{
   n->rt = this;
   m_nodes.push_back(std::move(n));
   return m_nodes.back().get();
}

Toy* Runtime::FindToy(const std::string& name) const
{
   for (const auto& t : m_toys)
      if (t->Name() == name)
         return t.get();
   return nullptr;
}

Toy* Runtime::GetToy(const ToyBinding& b)
{
   if (Toy* t = FindToy(b.toyName))
      return t;
   m_toys.push_back(std::make_unique<Toy>(b.toyName, std::max(1, b.width), std::max(1, b.height)));
   return m_toys.back().get();
}

int Runtime::ElementValue(char type, int number) const
{
   auto it = m_values.find(ElementKey(type, number));
   return it == m_values.end() ? 0 : it->second;
}

void Runtime::Add(int ledWizNumber, const TableConfig& table, const IniFile& ini, const std::vector<ToyBinding>& toys, const ShapeLibrary* shapes,
   const std::filesystem::path& iniDir, BuildReport& report)
{
   auto resolveColor = [&](const std::string& name, Rgba8& c) {
      if (name.empty())
         return false;
      if (ini.FindColor(name, c))
         return true;
      if (name[0] == '#' && (name.size() == 7 || name.size() == 9))
      {
         auto hex = [&](size_t i) { return static_cast<uint8_t>(std::strtol(name.substr(i, 2).c_str(), nullptr, 16)); };
         c = { hex(1), hex(3), hex(5), name.size() == 9 ? hex(7) : static_cast<uint8_t>(255) };
         return true;
      }
      return false;
   };

   for (const Column& col : table.columns)
   {
      for (const std::string& e : col.errors)
         report.warnings.push_back("column " + std::to_string(col.number) + ": " + e);
      if (col.settings.empty())
         continue;
      const ToyBinding* binding = nullptr;
      for (const ToyBinding& b : toys)
         if (b.ledWizNumber == ledWizNumber && b.output == col.firstOutput)
            binding = &b;
      if (!binding)
         continue; // a column for another device of this LedWiz equivalent
      if (!col.IsArea())
      {
         report.warnings.push_back("column " + std::to_string(col.number) + " (" + binding->toyName + ") has no area settings; DOF ignores it on LED strips");
         report.skipped += static_cast<int>(col.settings.size());
         continue;
      }
      Toy* toy = GetToy(*binding);

      int settingNumber = 0;
      for (const Setting& st : col.settings)
      {
         settingNumber++;
         const int layer = st.layer != -1 ? st.layer : settingNumber;
         const Area area = ComputeArea(*toy, static_cast<float>(st.areaLeft), static_cast<float>(st.areaTop), static_cast<float>(st.areaWidth), static_cast<float>(st.areaHeight));
         Rgba8 color;
         const bool hasColor = resolveColor(st.colorName, color);
         std::unique_ptr<Node> leaf;
         std::string why;

         if (!st.shapeName.empty())
         {
            const Shape* def = shapes ? shapes->Find(st.shapeName) : nullptr;
            const Image* img = shapes ? shapes->Bitmap() : nullptr;
            if (!def || !img)
               why = "unknown shape '" + st.shapeName + "'";
            else if (def->animated)
            {
               auto frames = AnimationFrames(*img, area, def->frame, def->left, def->top, def->width, def->height, def->animDirection, def->animFrameCount, def->animStepSize);
               if (hasColor)
                  for (auto& f : frames)
                     ColorScale(f, color);
               leaf = std::make_unique<AnimationLeaf>(toy, layer, area, std::move(frames), def->animFrameMs, def->animBehaviour);
            }
            else
            {
               PixelGrid px = img->Clip(def->frame, area.W(), area.H(), def->left, def->top, def->width, def->height);
               if (hasColor)
                  ColorScale(px, color);
               leaf = std::make_unique<BitmapLeaf>(toy, layer, area, std::move(px));
            }
         }
         else if (st.isBitmap)
         {
            // <rom>.png / .gif next to the ini files
            std::filesystem::path file;
            for (const char* ext : { ".png", ".gif", ".PNG", ".GIF" })
            {
               std::error_code ec;
               const auto p = iniDir / PathFromUtf8(table.romName + ext);
               if (std::filesystem::exists(p, ec))
               {
                  file = p;
                  break;
               }
            }
            if (file.empty())
               why = "bitmap " + table.romName + ".png/.gif not found";
            else
            {
               const std::string key = PathToUtf8(file);
               auto it = m_bitmaps.find(key);
               if (it == m_bitmaps.end())
               {
                  Image img;
                  std::string err;
                  if (!img.Load(file, err))
                     report.warnings.push_back(err);
                  it = m_bitmaps.emplace(key, std::move(img)).first;
               }
               const Image& img = it->second;
               if (img.frames.empty())
                  why = "bitmap " + key + " can't be read";
               else if (st.animStepCount > 1)
                  leaf = std::make_unique<AnimationLeaf>(toy, layer, area,
                     AnimationFrames(img, area, st.bitmapFrame, st.bitmapLeft, st.bitmapTop, st.bitmapWidth, st.bitmapHeight, st.animDirection, st.animStepCount, st.animStepSize),
                     st.animFrameMs, st.animBehaviour);
               else if (st.bitmapFrame < static_cast<int>(img.frames.size()))
                  leaf = std::make_unique<BitmapLeaf>(toy, layer, area, img.Clip(st.bitmapFrame, area.W(), area.H(), st.bitmapLeft, st.bitmapTop, st.bitmapWidth, st.bitmapHeight));
               else
                  why = "bitmap frame " + std::to_string(st.bitmapFrame) + " does not exist";
            }
         }
         else if (st.isPlasma)
         {
            Rgba8 c2;
            const bool hasColor2 = resolveColor(st.colorName2, c2);
            Rgba8 inactive = hasColor ? Transparent(color) : hasColor2 ? Transparent(c2) : Rgba8 {};
            leaf = std::make_unique<PlasmaLeaf>(toy, layer, area, hasColor ? color : Rgba8 { 255, 0, 0, 255 }, hasColor2 ? c2 : Rgba8 { 0, 255, 0, 255 }, inactive,
               st.plasmaSpeed, st.plasmaDensity);
         }
         else if (!hasColor)
            why = st.colorName.empty() ? "no color" : "unknown color '" + st.colorName + "'";
         else if (st.hasAreaDirection)
            leaf = std::make_unique<ShiftLeaf>(toy, layer, area, color, st.areaDirection, st.areaSpeed > 0 ? st.areaSpeed : 100, st.areaAcceleration);
         else if (st.flickerDensity > 0)
            leaf = std::make_unique<FlickerLeaf>(toy, layer, area, color, st.flickerDensity, st.flickerMinMs, st.flickerMaxMs, st.flickerFadeMs);
         else
            leaf = std::make_unique<ColorLeaf>(toy, layer, area, color, st.blink > 0);

         if (!leaf)
         {
            report.skipped++;
            report.warnings.push_back(binding->toyName + " setting " + std::to_string(settingNumber) + ": " + why);
            continue;
         }

         // Wrap the leaf like Configurator.SetupTable
         Node* finalNode = Own(std::move(leaf));
         RegisterTicker(finalNode);
         auto wrap = [&](std::unique_ptr<Node> w) {
            w->target = finalNode;
            finalNode = Own(std::move(w));
         };
         if (st.fadeUpMs > 0 || st.fadeDownMs > 0)
            wrap(std::make_unique<FadeNode>(st.fadeUpMs, st.fadeDownMs));
         if (st.blink != 0 && st.blinkIntervalMsNested > 0)
            wrap(std::make_unique<BlinkNode>(static_cast<int>(st.blinkIntervalMsNested * st.blinkPulseWidthNested / 100.0),
               static_cast<int>(st.blinkIntervalMsNested * (100 - st.blinkPulseWidthNested) / 100.0), st.blinkLow));
         if (st.blink != 0)
            wrap(std::make_unique<BlinkNode>(static_cast<int>(st.blinkIntervalMs * st.blinkPulseWidth / 100.0),
               static_cast<int>(st.blinkIntervalMs * (100 - st.blinkPulseWidth) / 100.0), st.blinkIntervalMsNested == 0 ? st.blinkLow : 0));
         if (st.durationMs > 0 || st.blink > 0)
            wrap(std::make_unique<DurationNode>(st.durationMs > 0 ? st.durationMs : (st.blink * 2 - 1) * st.blinkIntervalMs / 2 + 1));
         if (st.maxDurationMs > 0)
            wrap(std::make_unique<MaxDurationNode>(st.maxDurationMs));
         // libdof's default minimum duration for matrix toys is the non-RGB one (60 ms, GlobalConfig)
         wrap(std::make_unique<MinDurationNode>(st.minDurationMs > 0 ? st.minDurationMs : 60));
         if (st.extDurationMs > 0)
            wrap(std::make_unique<ExtendNode>(st.extDurationMs));
         if (st.waitMs > 0)
            wrap(std::make_unique<DelayNode>(st.waitMs));
         if (st.invert)
            wrap(std::make_unique<InvertNode>());
         if (!st.noBool)
            wrap(std::make_unique<FullRangeNode>());

         switch (st.control)
         {
         case Setting::Control::FixedOn:
            m_static.push_back(finalNode);
            break;
         case Setting::Control::Controlled:
            for (const std::string& e : Split(st.trigger, '|'))
            {
               const std::string el = Trim(e);
               if (el.size() < 2)
                  continue;
               if (el[0] == '$')
                  m_named.emplace_back(el.substr(1), finalNode);
               else
                  m_assigned[ElementKey(static_cast<char>(std::toupper(static_cast<unsigned char>(el[0]))), std::atoi(el.c_str() + 1))].push_back(finalNode);
            }
            break;
         case Setting::Control::Condition:
         {
            Condition cond;
            std::string err;
            if (!cond.Compile(st.condition, err))
            {
               report.skipped++;
               report.warnings.push_back(binding->toyName + " setting " + std::to_string(settingNumber) + ": condition " + st.condition + ": " + err);
               continue;
            }
            auto cn = std::make_unique<ConditionNode>(cond);
            cn->target = finalNode;
            Node* c = Own(std::move(cn));
            for (const auto& [t, n] : static_cast<ConditionNode*>(c)->Cond().Variables())
               m_assigned[ElementKey(t, n)].push_back(c);
            finalNode = c;
            break;
         }
         case Setting::Control::FixedOff:
            break;
         }
         m_chains++;
         report.effects++;
      }
   }
}

void Runtime::Start(double nowMs)
{
   m_scheduler.SetNow(nowMs);
   for (Node* n : m_static)
      n->Trigger({ '?', 0, 1 });
}

void Runtime::SetElement(char type, int number, int value, double nowMs)
{
   m_scheduler.RunUntil(nowMs);
   const uint64_t key = ElementKey(type, number);
   auto it = m_values.find(key);
   if (it != m_values.end() && it->second == value)
      return;
   m_values[key] = value;
   auto a = m_assigned.find(key);
   if (a == m_assigned.end())
      return;
   for (Node* n : a->second)
      n->Trigger({ type, number, value });
}

void Runtime::Update(double nowMs)
{
   m_scheduler.RunUntil(nowMs);
   for (Node* n : m_tickers)
      n->Tick(nowMs);
}

// ------------------------------------------------------------------------------------------------
// Conditions

namespace {

int Precedence(const std::string& op)
{
   if (op == "OR" || op == "NOR") return 1;
   if (op == "XOR") return 2;
   if (op == "AND" || op == "NAND") return 3;
   if (op == "NOT") return 4;
   if (op == "=" || op == "==" || op == "!=" || op == "<>" || op == "<" || op == "<=" || op == ">" || op == ">=") return 5;
   if (op == "+" || op == "-") return 6;
   if (op == "*" || op == "/" || op == "%") return 7;
   if (op == "NEG") return 8;
   return 0;
}

bool IsUnary(const std::string& op) { return op == "NOT" || op == "NEG"; }

} // namespace

bool Condition::Compile(const std::string& text, std::string& error)
{
   // Tokenize
   std::vector<Tok> toks;
   const std::string s = text;
   size_t i = 0;
   while (i < s.size())
   {
      const char c = s[i];
      if (std::isspace(static_cast<unsigned char>(c)))
      {
         i++;
         continue;
      }
      if (c == '(' || c == '[' || c == '{') { toks.push_back({ Tok::LP }); i++; continue; }
      if (c == ')' || c == ']' || c == '}') { toks.push_back({ Tok::RP }); i++; continue; }
      if (std::isdigit(static_cast<unsigned char>(c)) || (c == '.' && i + 1 < s.size() && std::isdigit(static_cast<unsigned char>(s[i + 1]))))
      {
         size_t j = i;
         while (j < s.size() && (std::isdigit(static_cast<unsigned char>(s[j])) || s[j] == '.'))
            j++;
         Tok t { Tok::Num };
         t.num = std::atof(s.substr(i, j - i).c_str());
         toks.push_back(t);
         i = j;
         continue;
      }
      if (std::isalpha(static_cast<unsigned char>(c)) || c == '_' || c == '$')
      {
         size_t j = i + 1;
         while (j < s.size() && (std::isalnum(static_cast<unsigned char>(s[j])) || s[j] == '_'))
            j++;
         std::string word = s.substr(i, j - i);
         for (char& ch : word)
            ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
         i = j;
         if (word == "AND" || word == "OR" || word == "XOR" || word == "NOT" || word == "NAND" || word == "NOR")
         {
            Tok t { Tok::Op };
            t.op = word;
            toks.push_back(t);
         }
         else if (word == "TRUE" || word == "FALSE")
         {
            Tok t { Tok::Num };
            t.num = word == "TRUE" ? 1 : 0;
            toks.push_back(t);
         }
         else if (word.size() >= 2 && std::string("LSWGMNEDCB").find(word[0]) != std::string::npos
            && std::all_of(word.begin() + 1, word.end(), [](char ch) { return std::isdigit(static_cast<unsigned char>(ch)) != 0; }))
         {
            Tok t { Tok::Var };
            t.type = word[0];
            t.index = std::atoi(word.c_str() + 1);
            toks.push_back(t);
            if (std::find(m_vars.begin(), m_vars.end(), std::make_pair(t.type, t.index)) == m_vars.end())
               m_vars.emplace_back(t.type, t.index);
         }
         else
         {
            error = "unknown name '" + word + "'";
            return false;
         }
         continue;
      }
      // operators
      static const char* ops[] = { "==", "!=", "<>", "<=", ">=", "&&", "||", "=", "<", ">", "+", "-", "*", "/", "%", "!", "&", "|" };
      bool found = false;
      for (const char* o : ops)
      {
         const size_t len = std::strlen(o);
         if (s.compare(i, len, o) == 0)
         {
            std::string op = o;
            if (op == "&&" || op == "&") op = "AND";
            else if (op == "||" || op == "|") op = "OR";
            else if (op == "!") op = "NOT";
            Tok t { Tok::Op };
            t.op = op;
            toks.push_back(t);
            i += len;
            found = true;
            break;
         }
      }
      if (!found)
      {
         error = std::string("unexpected '") + c + "'";
         return false;
      }
   }

   // Shunting yard to RPN
   m_rpn.clear();
   std::vector<Tok> stack;
   bool expectOperand = true;
   for (Tok t : toks)
   {
      switch (t.t)
      {
      case Tok::Num:
      case Tok::Var:
         m_rpn.push_back(t);
         expectOperand = false;
         break;
      case Tok::LP:
         stack.push_back(t);
         expectOperand = true;
         break;
      case Tok::RP:
         while (!stack.empty() && stack.back().t != Tok::LP)
         {
            m_rpn.push_back(stack.back());
            stack.pop_back();
         }
         if (stack.empty())
         {
            error = "unbalanced ')'";
            return false;
         }
         stack.pop_back();
         expectOperand = false;
         break;
      case Tok::Op:
         if (expectOperand && t.op == "-")
            t.op = "NEG";
         else if (expectOperand && t.op == "+")
            continue;
         if (IsUnary(t.op))
         {
            stack.push_back(t);
            expectOperand = true;
            break;
         }
         while (!stack.empty() && stack.back().t == Tok::Op && Precedence(stack.back().op) >= Precedence(t.op))
         {
            m_rpn.push_back(stack.back());
            stack.pop_back();
         }
         stack.push_back(t);
         expectOperand = true;
         break;
      case Tok::End:
         break;
      }
   }
   while (!stack.empty())
   {
      if (stack.back().t == Tok::LP)
      {
         error = "unbalanced '('";
         return false;
      }
      m_rpn.push_back(stack.back());
      stack.pop_back();
   }
   // Validate the stack depth
   int depth = 0;
   for (const Tok& t : m_rpn)
   {
      if (t.t == Tok::Num || t.t == Tok::Var)
         depth++;
      else if (IsUnary(t.op))
      {
         if (depth < 1) { error = "missing operand"; return false; }
      }
      else
      {
         if (depth < 2) { error = "missing operand"; return false; }
         depth--;
      }
   }
   if (depth != 1)
   {
      error = "malformed expression";
      return false;
   }
   return true;
}

double Condition::Evaluate(const std::function<double(char, int)>& value) const
{
   std::vector<double> st;
   st.reserve(16);
   for (const Tok& t : m_rpn)
   {
      if (t.t == Tok::Num)
         st.push_back(t.num);
      else if (t.t == Tok::Var)
         st.push_back(value(t.type, t.index));
      else if (t.op == "NOT")
         st.back() = st.back() == 0.0 ? 1.0 : 0.0;
      else if (t.op == "NEG")
         st.back() = -st.back();
      else
      {
         const double b = st.back();
         st.pop_back();
         const double a = st.back();
         double r = 0;
         const std::string& o = t.op;
         if (o == "AND") r = (a != 0 && b != 0);
         else if (o == "OR") r = (a != 0 || b != 0);
         else if (o == "XOR") r = ((a != 0) != (b != 0));
         else if (o == "NAND") r = !(a != 0 && b != 0);
         else if (o == "NOR") r = !(a != 0 || b != 0);
         else if (o == "=" || o == "==") r = (a == b);
         else if (o == "!=" || o == "<>") r = (a != b);
         else if (o == "<") r = (a < b);
         else if (o == "<=") r = (a <= b);
         else if (o == ">") r = (a > b);
         else if (o == ">=") r = (a >= b);
         else if (o == "+") r = a + b;
         else if (o == "-") r = a - b;
         else if (o == "*") r = a * b;
         else if (o == "/") r = b != 0 ? a / b : 0;
         else if (o == "%") r = b != 0 ? std::fmod(a, b) : 0;
         st.back() = r;
      }
   }
   return st.empty() ? 0.0 : st.back();
}

} // namespace teensyfx::dof
