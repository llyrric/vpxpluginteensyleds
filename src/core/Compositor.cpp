// SPDX-License-Identifier: GPL-3.0-or-later
#include "teensyfx/Compositor.h"
#include "teensyfx/Log.h"
#include "teensyfx/Util.h"

#include <algorithm>
#include <cmath>

namespace teensyfx {

// ---------------------------------------------------------------------------
// EffectLayer

void EffectLayer::Load(const std::vector<EffectSpec>& specs, const CabinetLayout& layout, std::vector<std::string>& warnings)
{
   m_effects.clear();
   m_instances.clear();
   m_layoutPixels = layout.Pixels();
   for (const EffectSpec& spec : specs)
   {
      Prepared p;
      p.spec = spec;
      p.effect = CreateEffect(spec.type);
      const std::string label = spec.id.empty() ? spec.type : spec.id;
      if (!p.effect)
      {
         warnings.push_back(label + ": unknown effect type '" + spec.type + "', skipped");
         continue;
      }
      std::vector<std::string> w;
      p.effect->Configure(spec.params, w);
      for (const std::string& s : w)
         warnings.push_back(label + ": " + s);
      std::vector<std::string> unknown;
      for (int zi : layout.ResolveZones(spec.zones, &unknown))
      {
         const Zone& z = layout.zones[static_cast<size_t>(zi)];
         for (int i = 0; i < z.PixelCount(); i++)
            p.pixels.push_back(z.pixelBase + i);
      }
      for (const std::string& u : unknown)
         warnings.push_back(label + ": no zone '" + u + "' on this cabinet");
      m_effects.push_back(std::move(p));
   }
   Reset();
}

void EffectLayer::Reset()
{
   m_instances.clear();
   m_startedAlways.assign(m_effects.size(), false);
   m_lastValues.clear();
   m_cooldownUntil.clear();
   m_lastMatch.assign(m_effects.size(), -1.0);
}

void EffectLayer::Start(size_t effectIndex, double now, float intensity, bool held, EventKey key)
{
   const Prepared& p = m_effects[effectIndex];
   size_t running = 0;
   for (const Instance& i : m_instances)
      if (i.effect == effectIndex)
         running++;
   if (running > 0)
   {
      switch (p.spec.retrigger)
      {
      case Retrigger::Ignore: return;
      case Retrigger::Restart:
         std::erase_if(m_instances, [effectIndex](const Instance& i) { return i.effect == effectIndex; });
         break;
      case Retrigger::Stack:
         if (running >= static_cast<size_t>(p.spec.maxInstances))
         {
            // drop the oldest instance of this effect
            const auto it = std::find_if(m_instances.begin(), m_instances.end(), [effectIndex](const Instance& i) { return i.effect == effectIndex; });
            if (it != m_instances.end())
               m_instances.erase(it);
         }
         break;
      }
   }
   Instance inst;
   inst.effect = effectIndex;
   inst.start = now;
   inst.intensity = intensity;
   inst.held = held;
   inst.seed = m_rng();
   const TablePoint* point = key != 0 && m_tableMap ? m_tableMap->Find(key) : nullptr;
   if (point && !p.pixels.empty())
   {
      // the event's place on the table (table y runs back to front, cabinet y front to back)
      inst.placed = true;
      inst.spotX = point->x;
      inst.spotY = 1.f - point->y;
      inst.hasEventColor = point->hasColor;
      inst.eventColor = point->color;
      inst.acrossMin = 1e9f;
      for (int pi : p.pixels)
      {
         float along, across;
         PlacedDistance(m_layoutPixels[static_cast<size_t>(pi)], inst.spotX, inst.spotY, along, across);
         inst.acrossMin = std::min(inst.acrossMin, across);
      }
   }
   else if (!p.pixels.empty())
   {
      // An event always lands on the same pixel (hash of its key), other starts on a random one
      uint32_t h = key != 0 ? key * 2654435761u : inst.seed;
      h ^= h >> 15;
      const PixelInfo& px = m_layoutPixels[static_cast<size_t>(p.pixels[h % p.pixels.size()])];
      inst.spotX = px.x;
      inst.spotY = px.y;
   }
   m_instances.push_back(inst);
}

void EffectLayer::UpdateHeld(size_t effectIndex, bool on, double now)
{
   Instance* active = nullptr;
   for (Instance& inst : m_instances)
      if (inst.effect == effectIndex && inst.held && inst.releaseAt < 0.0)
         active = &inst;
   if (on && !active)
      Start(effectIndex, now, 1.f, true);
   else if (!on && active)
      active->releaseAt = now;
}

void EffectLayer::Fire(size_t effectIndex, const RenderContext& ctx, float intensity)
{
   if (effectIndex < m_effects.size())
      Start(effectIndex, ctx.time, intensity, false);
}

bool EffectLayer::AnyOn(const Prepared& p, const GameState& state) const
{
   for (EventKey k : p.spec.trigger.events)
      if (state.IsOn(k))
         return true;
   for (char t : p.spec.trigger.anyOfType)
      if (state.AnyOn(t))
         return true;
   return false;
}

float EffectLayer::FollowLevel(const Prepared& p, const GameState& state) const
{
   float level = 0.f;
   for (EventKey k : p.spec.trigger.events)
      level = std::max(level, state.Level(k));
   for (char t : p.spec.trigger.anyOfType)
      level = std::max(level, state.MaxLevel(t));
   return level;
}

void EffectLayer::Update(const RenderContext& ctx, const std::vector<GameEvent>& events)
{
   using Mode = TriggerSpec::Mode;
   // Ambient / game start effects
   for (size_t i = 0; i < m_effects.size(); i++)
   {
      const Mode mode = m_effects[i].spec.trigger.mode;
      if ((mode == Mode::Always || mode == Mode::GameStart) && !m_startedAlways[i])
      {
         m_startedAlways[i] = true;
         Start(i, ctx.time, 1.f, mode == Mode::Always);
      }
   }
   if (m_lastMatch.size() != m_effects.size())
      m_lastMatch.assign(m_effects.size(), -1.0);
   // Event driven effects (edges are detected against our own copy of the previous values)
   for (const GameEvent& e : events)
   {
      int& last = m_lastValues[e.key];
      const int prev = last;
      last = e.value;
      if (prev == e.value)
         continue;
      const bool rising = e.value != 0 && prev == 0;
      const bool falling = e.value == 0 && prev != 0;
      for (size_t i = 0; i < m_effects.size(); i++)
      {
         const Prepared& p = m_effects[i];
         if (!p.spec.trigger.Matches(e.key))
            continue;
         auto cooledDown = [&]() {
            if (p.spec.cooldownMs <= 0)
               return true;
            double& until = m_cooldownUntil[(static_cast<uint64_t>(i) << 32) | e.key];
            if (ctx.time < until)
               return false;
            until = ctx.time + p.spec.cooldownMs / 1000.0;
            return true;
         };
         switch (p.spec.trigger.mode)
         {
         case Mode::Rise:
            // TeensyFX's own events (dmd_scene...) carry their strength in the value
            if (rising && cooledDown())
               Start(i, ctx.time, EventKeyType(e.key) == 'X' ? std::clamp(e.value / 255.f, 0.f, 1.f) : 1.f, false, e.key);
            break;
         case Mode::Fall:
            if (falling && cooledDown()) Start(i, ctx.time, 1.f, false, e.key);
            break;
         case Mode::While:
         case Mode::Follow:
            if (rising || falling)
               UpdateHeld(i, AnyOn(p, *ctx.state), ctx.time);
            break;
         case Mode::Idle:
            m_lastMatch[i] = ctx.time;
            break;
         default: break;
         }
      }
   }
   // Idle effects: run while none of their events changed for the idle time (counted from the table start)
   for (size_t i = 0; i < m_effects.size(); i++)
   {
      const TriggerSpec& t = m_effects[i].spec.trigger;
      if (t.mode != Mode::Idle)
         continue;
      if (m_lastMatch[i] < 0.0)
         m_lastMatch[i] = ctx.time;
      UpdateHeld(i, (ctx.time - m_lastMatch[i]) * 1000.0 >= t.idleMs, ctx.time);
   }
}

void EffectLayer::Render(const RenderContext& ctx, Canvas& canvas)
{
   if (!enabled || mix <= 0.f)
      return;
   const auto& pixels = ctx.layout->Pixels();
   for (auto it = m_instances.begin(); it != m_instances.end();)
   {
      const Prepared& p = m_effects[it->effect];
      const EffectSpec& s = p.spec;
      const double elapsedMs = (ctx.time - it->start) * 1000.0;
      float envelope = 1.f;
      bool finished = false;
      if (s.fadeInMs > 0)
         envelope *= static_cast<float>(std::min(1.0, elapsedMs / s.fadeInMs));
      if (s.durationMs > 0)
      {
         if (elapsedMs >= s.durationMs)
            finished = true;
         else if (s.fadeOutMs > 0 && !it->held)
            envelope *= static_cast<float>(std::min(1.0, (s.durationMs - elapsedMs) / s.fadeOutMs));
      }
      if (it->held && it->releaseAt >= 0.0)
      {
         const double sinceRelease = (ctx.time - it->releaseAt) * 1000.0;
         if (s.fadeOutMs <= 0 || sinceRelease >= s.fadeOutMs)
            finished = true;
         else
            envelope *= static_cast<float>(1.0 - sinceRelease / s.fadeOutMs);
      }
      if (finished)
      {
         it = m_instances.erase(it);
         continue;
      }
      float intensity = it->intensity;
      if (s.trigger.mode == TriggerSpec::Mode::Follow && it->releaseAt < 0.0)
         intensity *= FollowLevel(p, *ctx.state);

      // time slots: only inside the window of each cycle, with the effect's time restarting at the window
      double localMs = elapsedMs;
      if (s.repeatMs > 0)
      {
         const double c = std::fmod(elapsedMs, static_cast<double>(s.repeatMs));
         if (c < s.windowStartMs || c >= s.windowEndMs)
         {
            ++it;
            continue;
         }
         localMs = c - s.windowStartMs;
         if (s.windowFadeMs > 0)
            envelope *= static_cast<float>(std::clamp(std::min(localMs, s.windowEndMs - c) / s.windowFadeMs, 0.0, 1.0));
      }

      EffectFrame f;
      f.t = static_cast<float>(localMs / 1000.0) * s.speed;
      f.progress = s.durationMs > 0 ? static_cast<float>(std::clamp(elapsedMs / s.durationMs, 0.0, 1.0)) : 0.f;
      f.envelope = envelope * intensity;
      f.level = intensity;
      const Color* eventColor = it->hasEventColor ? &it->eventColor : nullptr;
      f.color = s.color.Resolve(*ctx.palette, eventColor);
      f.color2 = s.color2.Resolve(*ctx.palette, eventColor);
      if (!s.colors.Empty())
         f.color = s.colors.At(localMs, *ctx.palette, eventColor);
      if (!s.colors2.Empty())
         f.color2 = s.colors2.At(localMs, *ctx.palette, eventColor);
      f.colors = s.colors.Empty() ? nullptr : &s.colors;
      f.palette = ctx.palette;
      f.eventColor = eventColor;
      f.seed = it->seed;
      f.spotX = it->spotX;
      f.spotY = it->spotY;
      f.placed = it->placed;
      f.acrossMin = it->acrossMin;
      const float opacity = s.opacity * mix * (p.effect->UsesLevel() ? envelope : f.envelope);
      if (opacity > 0.f)
      {
         for (int idx : p.pixels)
         {
            Color c;
            const float a = p.effect->Shade(ctx, f, pixels[static_cast<size_t>(idx)], c);
            if (a > 0.f)
               canvas.pixels[static_cast<size_t>(idx)] = Blend(s.blend, canvas.pixels[static_cast<size_t>(idx)], c, a * opacity);
         }
      }
      ++it;
   }
}

// ---------------------------------------------------------------------------
// TestPatternLayer

namespace {
const int kOutputPins[8] = { 2, 14, 7, 8, 6, 20, 21, 5 }; // OctoWS2811 outputs 1-8
const Color kTestColors[8] = { { 1.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }, { 0.f, 0.f, 1.f }, { 1.f, 0.8f, 0.f }, { 0.f, 1.f, 1.f }, { 1.f, 0.f, 1.f }, { 1.f, 0.35f, 0.f },
   { 0.5f, 0.f, 1.f } };
const char* const kTestColorNames[8] = { "red", "green", "blue", "yellow", "cyan", "magenta", "orange", "purple" };
}

int TestPatternLayer::OutputPin(int output) { return output >= 0 && output < 8 ? kOutputPins[output] : -1; }
Color TestPatternLayer::OutputColor(int output) { return kTestColors[((output % 8) + 8) % 8]; }
const char* TestPatternLayer::OutputColorName(int output) { return kTestColorNames[((output % 8) + 8) % 8]; }
// blocks cycle through 6 colors (no orange / purple: too close to red / blue on LEDs)
Color TestPatternLayer::BlockColor(int block) { return kTestColors[block % 6]; }
const char* TestPatternLayer::BlockColorName(int block) { return kTestColorNames[block % 6]; }

size_t TestPatternLayer::CycleZone(double time, size_t zoneCount)
{
   return zoneCount == 0 ? 0 : static_cast<size_t>(time / kZoneSeconds) % zoneCount;
}

std::vector<std::string> TestPatternLayer::Legend(Pattern pattern, const CabinetLayout& layout)
{
   std::vector<std::string> lines;
   const auto zonesOn = [&](int output) {
      std::string names;
      for (const Zone& z : layout.zones)
         for (const PixelInfo& p : layout.Pixels())
            if (&layout.zones[p.zone] == &z && p.output == output)
            {
               names += (names.empty() ? "" : ", ") + z.name;
               break;
            }
      return names.empty() ? std::string("no zone") : names;
   };
   switch (pattern)
   {
   case Pattern::Outputs:
      for (int o = 0; o < 8; o++)
         if (layout.outputLengths[static_cast<size_t>(o)] > 0)
            lines.push_back("output " + std::to_string(o + 1) + " (Teensy pin " + std::to_string(OutputPin(o)) + "): " + OutputColorName(o) + ", "
               + std::to_string(layout.outputLengths[static_cast<size_t>(o)]) + " LEDs (" + zonesOn(o) + "), first LED white");
      break;
   case Pattern::Blocks:
      for (int o = 0; o < 8; o++)
      {
         const int len = layout.outputLengths[static_cast<size_t>(o)];
         if (len <= 0)
            continue;
         std::string line = "output " + std::to_string(o + 1) + " (pin " + std::to_string(OutputPin(o)) + "), blocks of " + std::to_string(kBlockSize) + " LEDs:";
         for (int b = 0; b * kBlockSize < len; b++)
            line += " " + std::to_string(b * kBlockSize + 1) + "-" + std::to_string(std::min(len, (b + 1) * kBlockSize)) + " " + BlockColorName(b);
         lines.push_back(line + " (first LED of each block white)");
      }
      break;
   case Pattern::ZoneByZone:
      for (size_t i = 0; i < layout.zones.size(); i++)
      {
         const Zone& z = layout.zones[i];
         int output = -1;
         for (const PixelInfo& p : layout.Pixels())
            if (p.zone == i)
            {
               output = p.output;
               break;
            }
         lines.push_back("zone " + std::to_string(i + 1) + ": " + z.name + " (output " + std::to_string(output + 1) + ", pin " + std::to_string(OutputPin(output)) + ")");
      }
      break;
   default: break;
   }
   return lines;
}

void TestPatternLayer::Render(const RenderContext& ctx, Canvas& canvas)
{
   const auto& pixels = ctx.layout->Pixels();
   const auto& zones = ctx.layout->zones;
   const float t = static_cast<float>(ctx.time);
   for (size_t i = 0; i < pixels.size(); i++)
   {
      const PixelInfo& p = pixels[i];
      const Zone& z = zones[p.zone];
      Color c;
      switch (pattern)
      {
      case Pattern::ZoneColors:
      {
         // One hue per zone; the first LED of the zone (in wiring order) is white
         c = Color::FromHSV(static_cast<float>(p.zone) / static_cast<float>(std::max<size_t>(1, zones.size())), 1.f, 0.6f);
         int x0 = 0, y0 = 0;
         z.arrangement.LedToXY(0, z.width, z.height, x0, y0);
         if (p.px == x0 && p.py == y0)
            c = Color::White();
         break;
      }
      case Pattern::Chase:
      {
         // A dot (strips) or column (matrices) running along the "auto" axis: front -> back on rails, left -> right on matrices.
         // Top row of matrices in green, to check the vertical orientation.
         const float pos = AxisValue(Axis::Auto, p, z);
         const float head = std::fmod(t * 0.5f, 1.f);
         const float d = std::abs(pos - head);
         c = Color::White() * std::max(0.f, 1.f - d * 25.f);
         if (z.IsMatrix() && p.py == 0)
            c = c + Color(0.f, 0.35f, 0.f);
         break;
      }
      case Pattern::Rgb:
      {
         const int phase = static_cast<int>(t) % 3;
         c = phase == 0 ? Color(1.f, 0.f, 0.f) : phase == 1 ? Color(0.f, 1.f, 0.f) : Color(0.f, 0.f, 1.f);
         c *= 0.5f;
         break;
      }
      case Pattern::White: c = Color(0.3f, 0.3f, 0.3f); break;
      case Pattern::Outputs:
         // one color per Teensy output (pin), in wiring order; the first LED of the output is white
         c = p.offset == 0 ? Color::White() : OutputColor(p.output) * 0.6f;
         break;
      case Pattern::Blocks:
         // the color changes every 64 LEDs along the wire (one 8x8 panel); the first LED of each block is white
         c = p.offset % kBlockSize == 0 ? Color::White() : BlockColor(p.offset / kBlockSize) * 0.6f;
         break;
      case Pattern::ZoneByZone:
         // one zone at a time, all in the same white, to compare them
         c = p.zone == CycleZone(ctx.time, zones.size()) ? Color(0.5f, 0.5f, 0.5f) : Color::Black();
         break;
      case Pattern::Off: default: break;
      }
      canvas.pixels[i] = c;
   }
}

// ---------------------------------------------------------------------------
// Compositor

void Compositor::Configure(const CabinetLayout& layout)
{
   m_canvas.Resize(static_cast<size_t>(layout.TotalPixels()));
}

Layer& Compositor::Add(std::unique_ptr<Layer> layer)
{
   m_layers.push_back(std::move(layer));
   return *m_layers.back();
}

Layer* Compositor::Find(std::string_view name) const
{
   for (const auto& l : m_layers)
      if (name == l->Name())
         return l.get();
   return nullptr;
}

void Compositor::Update(const RenderContext& ctx, const std::vector<GameEvent>& events)
{
   for (const auto& l : m_layers)
      l->Update(ctx, events);
}

const Canvas& Compositor::Render(const RenderContext& ctx)
{
   m_canvas.Clear();
   const TestPatternLayer* test = dynamic_cast<const TestPatternLayer*>(Find("test"));
   if (test && test->pattern != TestPatternLayer::Pattern::Off)
   {
      Find("test")->Render(ctx, m_canvas);
      return m_canvas;
   }
   for (const auto& l : m_layers)
      if (l->enabled && l.get() != test)
         l->Render(ctx, m_canvas);
   return m_canvas;
}

void Compositor::Reset()
{
   for (const auto& l : m_layers)
      l->Reset();
}

// ------------------------------------------------------------------------------------------------
// LegacyDofLayer

void LegacyDofLayer::SetRuntime(std::shared_ptr<dof::Runtime> runtime, const CabinetLayout& layout, double now)
{
   m_runtime = std::move(runtime);
   m_bindings.clear();
   if (!m_runtime)
      return;
   for (const auto& toy : m_runtime->Toys())
   {
      const int zi = layout.FindZone(toy->Name());
      if (zi < 0)
      {
         LogWarn("DOF: no zone '" + toy->Name() + "' in the layout");
         continue;
      }
      const Zone& z = layout.zones[static_cast<size_t>(zi)];
      if (z.width != toy->Width() || z.height != toy->Height())
      {
         LogWarn("DOF: zone '" + z.id + "' is " + std::to_string(z.width) + "x" + std::to_string(z.height) + " but its DOF toy is " + std::to_string(toy->Width()) + "x"
            + std::to_string(toy->Height()));
         continue;
      }
      m_bindings.push_back({ toy.get(), z.pixelBase });
   }
   m_runtime->Start(now * 1000.0);
}

void LegacyDofLayer::Update(const RenderContext& ctx, const std::vector<GameEvent>& events)
{
   if (!m_runtime)
      return;
   for (const GameEvent& e : events)
      if (EventKeyType(e.key) != 'X') // TeensyFX's own events mean nothing to DOF
         m_runtime->SetElement(EventKeyType(e.key), EventKeyIndex(e.key), e.value, e.time * 1000.0);
   m_runtime->Update(ctx.time * 1000.0);
}

void LegacyDofLayer::Render(const RenderContext& ctx, Canvas& canvas)
{
   (void)ctx;
   if (!m_runtime || !enabled || mix <= 0.f)
      return;
   const float scale = mix / 255.f;
   for (const Binding& b : m_bindings)
   {
      b.toy->Composite(m_rgb);
      const size_t n = m_rgb.size() / 3;
      for (size_t i = 0; i < n; i++)
      {
         const size_t p = static_cast<size_t>(b.pixelBase) + i;
         if (p >= canvas.pixels.size())
            break;
         canvas.pixels[p] += Color(m_rgb[i * 3] * scale, m_rgb[i * 3 + 1] * scale, m_rgb[i * 3 + 2] * scale);
      }
   }
}

void LegacyDofLayer::Reset()
{
   // A new game: same table config, fresh effect state
   m_runtime.reset();
   m_bindings.clear();
}

} // namespace teensyfx
